#include "fat.h"
#include "exfat.h"
#include "fat_parts.h"
#include "other_files.h"
#include "string.h"

#include <stddef.h>

#define MAX_FOLDER_ENTRIES 65536
#define MAX_EXFAT_ENTRIES (1 << 23)

#define DATE_1980_01_01 0x00210000

#define LETTERS_PER_PIECE 13 // of a long name
#define MAX_SHORT_NAME_TRIES 1000

const char* fat_error(enum FatResult result) {
    switch (result) {
        case FAT_OK: return "OK";
        case FAT_NOT_FOUND: return "not found";
        case FAT_EXISTS: return "already exists";
        case FAT_NOT_A_FOLDER: return "not a folder";
        case FAT_IS_A_FOLDER: return "is a folder";
        case FAT_NOT_EMPTY: return "folder is not empty";
        case FAT_READ_ONLY: return "is read-only";
        case FAT_BAD_NAME: return "names can't have \" * : < > ? \\ | or end with a dot or space";
        case FAT_FULL: return "drive or folder is full";
        case FAT_DAMAGED: return "drive is damaged";
        case FAT_DEVICE_ERROR: return "drive error";
        case FAT_NOT_ALLOWED: return "you don't have permission";
        case FAT_TOO_BIG: return "the file is too big for this";
        case FAT_CANT_READ: return "encrypted, or packed in an unknown way";
        case FAT_NO_LABELS: return "only ext4 and Btrfs drives can do that";
        case FAT_OTHER_PART: return "that is in another subvolume";
    }

    return "unknown error";
}

// ---- Drives with other file systems ----

static bool is_only_read(const struct FatVolume* volume) {
    return volume->other != NULL && !volume->can_write;
}

static bool is_other(const struct FatVolume* volume) {
    return volume->other != NULL;
}

static const struct FatVolume* kept_volume = NULL;
static FatPlace kept_place;

void fat_keep_file(const struct FatVolume* volume, const struct FatEntry* entry) {
    kept_volume = volume;
    kept_place = entry != NULL ? entry->cluster : 0;
}

static bool is_kept(const struct FatVolume* volume, FatPlace place) {
    return volume == kept_volume && place != 0 && (is_other(volume) ? place == kept_place : first_of(place) == first_of(kept_place));
}

// Capital letters matter there, so names can differ only in those. The one with exactly the
// right letters wins, or else the first.
static enum FatResult find_in_other(struct FatVolume* volume, FatPlace folder, const char* name, struct FatEntry* entry) {
    struct FatEntry next;
    uint32_t index = 0;
    bool is_found = false;
    enum FatResult result;

    while ((result = volume->other->next_entry(volume, folder, &index, name, &next)) == FAT_OK) {
        if (!same_name(next.name, name)) {
            continue;
        }
        bool is_exact = strcmp(next.name, name) == 0;
        if (is_exact || !is_found) {
            *entry = next;
            is_found = true;
        }
        if (is_exact) {
            break;
        }
    }
    return is_found ? FAT_OK : result;
}

// ---- Saying that a drive is being changed ----

// A bit in the first sector
#define FLAG_PLACE_FAT16 37
#define FLAG_PLACE_FAT32 65
#define FLAG_PLACE_EXFAT 106
#define FLAG_FAT (1 << 0)
#define FLAG_EXFAT (1 << 1)
#define PERCENT_USED 112 // exFAT only: how full it is, which we don't keep up to date
#define PERCENT_UNKNOWN 0xFF

static uint8_t* find_flag(const struct FatVolume* volume, uint8_t* boot) {
    return boot + (volume->is_exfat ? FLAG_PLACE_EXFAT : volume->is_fat32 ? FLAG_PLACE_FAT32 : FLAG_PLACE_FAT16);
}

static uint8_t flag_of(const struct FatVolume* volume) {
    return volume->is_exfat ? FLAG_EXFAT : FLAG_FAT;
}

bool fat_set_dirty(struct FatVolume* volume) {
    struct BlockDevice* device = volume->device;
    uint8_t boot[SECTOR_SIZE];

    volume->is_quiet = false;
    if (volume->is_dirty) {
        return true;
    }
    if (!device->read(device, volume->start, boot)) {
        return false;
    }
    *find_flag(volume, boot) |= flag_of(volume);
    if (volume->is_exfat) {
        boot[PERCENT_USED] = PERCENT_UNKNOWN;
    }

    // it must be there before anything else is
    volume->is_dirty = device->write(device, volume->start, boot) && device->flush(device);
    return volume->is_dirty;
}

static bool set_clean(struct FatVolume* volume) {
    struct BlockDevice* device = volume->device;
    uint8_t boot[SECTOR_SIZE];

    // first everything else
    if (!device->flush(device) || !device->read(device, volume->start, boot)) {
        return false;
    }
    *find_flag(volume, boot) &= ~flag_of(volume);
    if (!device->write(device, volume->start, boot)) {
        return false;
    }
    volume->is_dirty = false;
    return device->flush(device);
}

bool fat_set_clean(struct FatVolume* volume) {
    if (is_other(volume)) {
        return !volume->is_dirty || volume->other->changes->commit(volume) == FAT_OK;
    }
    return !volume->is_dirty || volume->stays_dirty || volume->num_unfinished > 0 || set_clean(volume);
}

// ---- Clusters and the file allocation table ----

bool fat_is_cluster(const struct FatVolume* volume, FatPlace place) {
    uint32_t end = volume->num_clusters + 2;

    return first_of(place) >= 2 && first_of(place) < end && run_of(place) <= end - first_of(place);
}

uint64_t fat_cluster_sector(const struct FatVolume* volume, FatPlace place) {
    return volume->data_start + (uint64_t) (first_of(place) - 2) * volume->sectors_per_cluster;
}

static uint32_t cluster_size(struct FatVolume* volume) {
    return volume->sectors_per_cluster * SECTOR_SIZE;
}

static bool write_data_many(struct FatVolume* volume, uint64_t sector, uint32_t count, const uint8_t* data) {
    struct BlockDevice* device = volume->device;

    if (is_other(volume)) {
        return false; // nobody should get here
    }
    // the sector may have belonged to a folder before
    if (volume->folder_sector >= sector && volume->folder_sector - sector < count) {
        volume->folder_sector = NO_SECTOR;
    }

    if (count > 1 && count <= BLOCK_MOST_SECTORS && device->write_many != NULL) {
        return device->write_many(device, sector, count, data);
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!device->write(device, sector + i, data + i * SECTOR_SIZE)) {
            return false;
        }
    }
    return true;
}

static bool write_data(struct FatVolume* volume, uint64_t sector, const void* data) {
    return write_data_many(volume, sector, 1, data);
}

static bool load_fat(struct FatVolume* volume, uint64_t sector) {
    if (volume->fat_sector == sector) {
        return true;
    }

    volume->fat_sector = NO_SECTOR;
    if (!volume->device->read(volume->device, volume->fat_start + sector, volume->fat_cache)) {
        return false;
    }

    volume->fat_sector = sector;
    return true;
}

static uint32_t link_size(const struct FatVolume* volume) {
    return volume->is_fat32 || volume->is_exfat ? 4 : 2;
}

// Load what the table says about a cluster. NULL if that fails.
static uint8_t* load_link(struct FatVolume* volume, uint32_t cluster) {
    uint64_t offset = (uint64_t) cluster * link_size(volume);

    return load_fat(volume, offset / SECTOR_SIZE) ? volume->fat_cache + offset % SECTOR_SIZE : NULL;
}

bool fat_get_next(struct FatVolume* volume, FatPlace place, FatPlace* next) {
    if (run_of(place) > 0) {
        *next = run_of(place) > 1 ? make_run(first_of(place) + 1, run_of(place) - 1) : END_OF_CHAIN;
        return true;
    }

    const uint8_t* data = load_link(volume, first_of(place));
    if (data == NULL) {
        return false;
    }
    uint32_t link = link_size(volume) == 2 ? get16(data) : volume->is_fat32 ? get32(data) & 0x0FFFFFFF : get32(data);
    uint32_t end = link_size(volume) == 2 ? 0xFFF8 : volume->is_fat32 ? 0x0FFFFFF8 : 0xFFFFFFF8;
    *next = link >= end ? END_OF_CHAIN : link;
    return true;
}

static void change_link(const struct FatVolume* volume, uint8_t* data, uint32_t next) {
    if (volume->is_exfat) {
        set32(data, next == END_OF_CHAIN ? 0xFFFFFFFF : next);
    } else if (volume->is_fat32) {
        // the top 4 bits are reserved and must not change
        set32(data, (get32(data) & 0xF0000000) | next);
    } else {
        set16(data, next & 0xFFFF);
    }
}

// Save the sector of the table that was loaded last.
static bool save_fat(struct FatVolume* volume) {
    if (!fat_set_dirty(volume)) {
        volume->fat_sector = NO_SECTOR;
        return false;
    }
    for (uint32_t i = 0; i < volume->num_fats; i++) {
        uint64_t sector = volume->fat_start + (uint64_t) i * volume->sectors_per_fat + volume->fat_sector;

        if (!volume->device->write(volume->device, sector, volume->fat_cache)) {
            volume->fat_sector = NO_SECTOR;
            volume->stays_dirty = true;
            return false;
        }
    }

    return true;
}

static bool set_next(struct FatVolume* volume, FatPlace place, FatPlace next) {
    uint8_t* data = load_link(volume, first_of(place));

    if (data == NULL) {
        return false;
    }
    change_link(volume, data, first_of(next));
    return save_fat(volume);
}

bool fat_change_next(struct FatVolume* volume, uint32_t cluster, FatPlace next) {
    uint8_t* data = load_link(volume, cluster);

    if (data != NULL) {
        change_link(volume, data, first_of(next));
    }
    return data != NULL;
}

bool fat_save_table(struct FatVolume* volume) {
    return save_fat(volume);
}

// Write clusters that are next to each other into the table, so that others can follow.
static bool make_chain(struct FatVolume* volume, FatPlace* place) {
    uint32_t count = run_of(*place);
    uint32_t first = first_of(*place);

    for (uint32_t i = 0; i < count; i++) {
        uint8_t* data = load_link(volume, first + i);

        if (data == NULL) {
            return false;
        }
        change_link(volume, data, i + 1 < count ? first + i + 1 : END_OF_CHAIN);

        // save a whole sector at once
        if ((i + 1 == count || (first + i + 1) % (SECTOR_SIZE / 4) == 0) && !save_fat(volume)) {
            return false;
        }
    }
    *place = first;
    return true;
}

enum FatResult fat_count_free(struct FatVolume* volume, uint32_t* start, uint32_t count, uint32_t* num_free) {
    if (is_other(volume)) {
        return volume->other->count_free(volume, start, count, num_free);
    }
    for (; count > 0 && fat_is_cluster(volume, *start); count--) {
        FatPlace next = 0;
        bool is_used = false;

        if (!(volume->is_exfat ? exfat_is_used(volume, *start, &is_used) : fat_get_next(volume, *start, &next))) {
            return FAT_DEVICE_ERROR;
        }
        *num_free += !is_used && next == 0;
        (*start)++;
    }
    if (!fat_is_cluster(volume, *start)) {
        *start = 0;
    }
    return FAT_OK;
}

// FAT32 stores a count of free clusters. We don't keep it up to date, so mark
// it as unknown and other systems will count again.
static bool clear_free_count(struct FatVolume* volume) {
    if (volume->info_sector == 0) {
        return true;
    }

    uint8_t data[SECTOR_SIZE];
    if (!volume->device->read(volume->device, volume->info_sector, data)) {
        return false;
    }

    if (get32(data) == 0x41615252 && get32(data + 484) == 0x61417272) {
        set32(data + 488, 0xFFFFFFFF);
        set32(data + 492, 0xFFFFFFFF);
        if (!volume->device->write(volume->device, volume->info_sector, data)) {
            return false;
        }
    }

    volume->info_sector = 0;
    return true;
}

static enum FatResult find_free(struct FatVolume* volume, uint32_t* found) {
    if (volume->is_exfat) {
        return exfat_find_free(volume, found);
    }

    for (uint32_t i = 0; i < volume->num_clusters; i++) {
        uint32_t cluster = 2 + (volume->next_free - 2 + i) % volume->num_clusters;
        FatPlace next;

        if (!fat_get_next(volume, cluster, &next)) {
            return FAT_DEVICE_ERROR;
        }
        if (next == 0) {
            *found = cluster;
            return FAT_OK;
        }
    }

    return FAT_FULL;
}

static bool set_free(struct FatVolume* volume, uint32_t cluster) {
    return set_next(volume, cluster, 0) && (!volume->is_exfat || exfat_mark(volume, cluster, 1, false));
}

// Take a free cluster and add it after another one (0 to start a new chain).
static enum FatResult add_cluster(struct FatVolume* volume, FatPlace previous, FatPlace* added) {
    uint32_t cluster;

    if (!clear_free_count(volume)) {
        return FAT_DEVICE_ERROR;
    }
    enum FatResult result = find_free(volume, &cluster);
    if (result != FAT_OK) {
        return result;
    }

    if ((volume->is_exfat && !exfat_mark(volume, cluster, 1, true)) || !set_next(volume, cluster, END_OF_CHAIN)) {
        return FAT_DEVICE_ERROR;
    }
    if (previous != 0 && !set_next(volume, previous, cluster)) {
        set_free(volume, cluster);
        return FAT_DEVICE_ERROR;
    }

    volume->next_free = 2 + (cluster - 1) % volume->num_clusters;
    *added = cluster;
    return FAT_OK;
}

static enum FatResult free_chain(struct FatVolume* volume, FatPlace place) {
    if (!clear_free_count(volume)) {
        return FAT_DEVICE_ERROR;
    }

    if (run_of(place) > 0) {
        if (!fat_is_cluster(volume, place)) {
            return FAT_DAMAGED;
        }
        return exfat_mark(volume, first_of(place), run_of(place), false) ? FAT_OK : FAT_DEVICE_ERROR;
    }

    // Each cluster is freed as we go, so a damaged chain that loops back on
    // itself reaches a free cluster (0) and stops.
    while (fat_is_cluster(volume, place)) {
        FatPlace next;

        if (!fat_get_next(volume, place, &next) || !set_free(volume, first_of(place))) {
            return FAT_DEVICE_ERROR;
        }

        place = next;
    }

    return FAT_OK;
}

static enum FatResult flush(struct FatVolume* volume) {
    if (!volume->device->flush(volume->device)) {
        volume->stays_dirty = true;
        return FAT_DEVICE_ERROR;
    }
    return FAT_OK;
}

// ---- Folders ----

static uint32_t most_entries(const struct FatVolume* volume) {
    return volume->is_exfat ? MAX_EXFAT_ENTRIES : MAX_FOLDER_ENTRIES;
}

enum FatResult fat_load_entry(struct FatVolume* volume, FatPlace folder, uint32_t index, uint8_t** data) {
    uint64_t sector = index / ENTRIES_PER_SECTOR;

    if (index >= most_entries(volume)) {
        return FAT_NOT_FOUND;
    }

    if (folder == 0 && volume->root_entries > 0) {
        if (index >= volume->root_entries) {
            return FAT_NOT_FOUND;
        }
        sector += volume->root_start;
    } else {
        FatPlace cluster = folder == 0 ? volume->root_cluster : folder;

        for (uint64_t skip = sector / volume->sectors_per_cluster; skip > 0; skip--) {
            if (!fat_is_cluster(volume, cluster)) {
                return FAT_DAMAGED;
            }
            if (!fat_get_next(volume, cluster, &cluster)) {
                return FAT_DEVICE_ERROR;
            }
            if (cluster == END_OF_CHAIN) {
                return FAT_NOT_FOUND;
            }
        }

        if (!fat_is_cluster(volume, cluster)) {
            return FAT_DAMAGED;
        }
        sector = fat_cluster_sector(volume, cluster) + sector % volume->sectors_per_cluster;
    }

    if (volume->folder_sector != sector) {
        volume->folder_sector = NO_SECTOR;
        if (!volume->device->read(volume->device, sector, volume->folder_cache)) {
            return FAT_DEVICE_ERROR;
        }
        volume->folder_sector = sector;
    }

    *data = volume->folder_cache + index % ENTRIES_PER_SECTOR * ENTRY_SIZE;
    return FAT_OK;
}

enum FatResult fat_save_entry(struct FatVolume* volume) {
    if (!fat_set_dirty(volume)) {
        volume->folder_sector = NO_SECTOR;
        return FAT_DEVICE_ERROR;
    }
    if (!volume->device->write(volume->device, volume->folder_sector, volume->folder_cache)) {
        volume->folder_sector = NO_SECTOR;
        volume->stays_dirty = true;
        return FAT_DEVICE_ERROR;
    }

    return FAT_OK;
}

static uint8_t short_name_checksum(const uint8_t* name) {
    uint8_t sum = 0;

    for (int i = 0; i < 11; i++) {
        sum = (uint8_t) ((sum << 7) | (sum >> 1)) + name[i];
    }

    return sum;
}

// "NOTES   TXT" -> "notes.txt"
void fat_read_short_name(const uint8_t* data, char* name) {
    size_t length = 0;
    bool has_dot = false;

    for (int i = 0; i < 11; i++) {
        if (data[i] == ' ') {
            continue;
        }
        if (i >= 8 && !has_dot) {
            name[length++] = '.';
            has_dot = true;
        }
        name[length++] = data[i] > ' ' && data[i] < 127 ? to_lower(data[i]) : '?';
    }

    name[length] = '\0';
}

// Where the characters are in one piece of a long name
static const uint8_t piece_offsets[LETTERS_PER_PIECE] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

// Copy one piece of a long name into place.
void fat_read_long_name_piece(const uint8_t* data, char* name) {
    size_t start = ((data[0] & 0x1F) - 1) * LETTERS_PER_PIECE;

    for (size_t i = 0; i < LETTERS_PER_PIECE && start + i < FAT_NAME_SIZE - 1; i++) {
        uint16_t character = get16(data + piece_offsets[i]);

        if (character == 0) {
            name[start + i] = '\0';
            return;
        }
        name[start + i] = character >= ' ' && character < 127 ? (char) character : '?';
    }
}

enum FatResult fat_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, struct FatEntry* entry) {
    if (is_other(volume)) {
        return volume->other->next_entry(volume, folder, index, NULL, entry);
    }
    if (volume->is_exfat) {
        return exfat_next_entry(volume, folder, index, entry);
    }

    // Long names are stored in pieces, last piece first, before the real entry.
    int pieces_left = -1;
    uint8_t checksum = 0;
    uint32_t first_index = 0;

    while (true) {
        uint8_t* data;
        enum FatResult result = fat_load_entry(volume, folder, *index, &data);

        if (result != FAT_OK) {
            return result;
        }

        if (data[0] == ENTRY_END) {
            return FAT_NOT_FOUND;
        }

        uint32_t current = (*index)++;
        uint8_t attributes = data[11];

        if (data[0] == ENTRY_DELETED) {
            pieces_left = -1;
            continue;
        }

        if ((attributes & 0x3F) == ATTRIBUTE_LONG_NAME) {
            int number = data[0] & 0x1F;

            if ((data[0] & 0x40) && number >= 1 && number <= 20) {
                memset(entry->name, 0, FAT_NAME_SIZE);
                pieces_left = number;
                checksum = data[13];
                first_index = current;
            }

            if (pieces_left > 0 && number == pieces_left && data[13] == checksum) {
                fat_read_long_name_piece(data, entry->name);
                pieces_left--;
            } else {
                pieces_left = -1;
            }
            continue;
        }

        if ((attributes & ATTRIBUTE_LABEL) || data[0] == '.') {
            pieces_left = -1;
            continue;
        }

        fat_read_short_name(data, entry->short_name);
        if (pieces_left != 0 || checksum != short_name_checksum(data) || entry->name[0] == '\0') {
            memcpy(entry->name, entry->short_name, sizeof(entry->short_name));
            first_index = current;
        }

        entry->is_folder = attributes & ATTRIBUTE_FOLDER;
        entry->is_read_only = attributes & ATTRIBUTE_READ_ONLY;
        entry->size = entry->is_folder ? 0 : get32(data + 28);
        entry->cluster = get16(data + 26);
        entry->changed = get32(data + 22);
        if (volume->is_fat32) {
            entry->cluster |= (uint32_t) (get16(data + 20) & 0x0FFF) << 16;
        }
        entry->written = entry->size;
        entry->folder = folder;
        entry->first_index = first_index;
        entry->last_index = current;

        // a folder that points at cluster 0 would look like the root folder
        if (entry->is_folder && !fat_is_cluster(volume, entry->cluster)) {
            return FAT_DAMAGED;
        }

        return FAT_OK;
    }
}

static enum FatResult find_in_folder(struct FatVolume* volume, FatPlace folder, const char* name, struct FatEntry* entry) {
    uint32_t index = 0;
    enum FatResult result;

    if (is_other(volume)) {
        return find_in_other(volume, folder, name, entry);
    }
    while ((result = fat_next_entry(volume, folder, &index, entry)) == FAT_OK) {
        if (same_name(entry->name, name) || (!volume->is_exfat && same_name(entry->short_name, name))) {
            return FAT_OK;
        }
    }

    return result;
}

// Copy the next part of a path and move past it. False at the end of the path.
static bool next_part(const char** path, char part[FAT_NAME_SIZE]) {
    size_t length = 0;

    while (**path == '/') {
        (*path)++;
    }

    while (**path != '\0' && **path != '/') {
        if (length < FAT_NAME_SIZE - 1) {
            part[length++] = **path;
        }
        (*path)++;
    }

    part[length] = '\0';
    return length > 0;
}

void fat_start(struct FatVolume* volume, struct FatEntry* entry) {
    memset(entry, 0, sizeof(*entry));
    entry->is_folder = true;
    if (is_other(volume) && volume->other->describe_root != NULL) {
        volume->other->describe_root(volume, entry);
    }
}

enum FatResult fat_enter(struct FatVolume* volume, const char* name, struct FatEntry* entry) {
    return entry->is_folder ? find_in_folder(volume, entry->cluster, name, entry) : FAT_NOT_A_FOLDER;
}

enum FatResult fat_find(struct FatVolume* volume, const char* path, struct FatEntry* entry) {
    char part[FAT_NAME_SIZE];

    fat_start(volume, entry);
    while (next_part(&path, part)) {
        enum FatResult result = fat_enter(volume, part, entry);
        if (result != FAT_OK) {
            return result;
        }
    }

    return FAT_OK;
}

// ---- New names ----
// Every file has a short name, like NOTES.TXT. If that can't show the whole name, or
// that it has capital letters, the real one is stored before it in pieces.

struct NewName {
    FatPlace folder;
    struct FatEntry parent; // the folder itself, unless it is the root folder
    uint8_t short_name[11];
    const char* long_name; // NULL if the short one is enough
    uint32_t num_entries; // the pieces and the short name. exFAT only has pieces.
};

static bool is_allowed_in_short_name(char character) {
    if ((character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9')) {
        return true;
    }
    for (const char* symbol = "!#$%&'()-@^_`{}~"; *symbol != '\0'; symbol++) {
        if (character == *symbol) {
            return true;
        }
    }

    return false;
}

static bool is_good_name(const char* name) {
    size_t length = strlen(name);

    if (length == 0 || length >= FAT_NAME_SIZE || name[length - 1] == '.' || name[length - 1] == ' ') {
        return false;
    }
    for (; *name != '\0'; name++) {
        if (*name < ' ' || *name > '~') {
            return false;
        }
        for (const char* symbol = "\"*/:<>?\\|"; *symbol != '\0'; symbol++) {
            if (*name == *symbol) {
                return false;
            }
        }
    }

    return true;
}

static bool has_capital(const char* name) {
    for (; *name != '\0'; name++) {
        if (*name != to_lower(*name)) {
            return true;
        }
    }

    return false;
}

// "notes.txt" -> "NOTES   TXT". False if it doesn't fit.
static bool make_short_name(const char* name, uint8_t short_name[11]) {
    size_t position = 0;
    size_t end = 8;

    memset(short_name, ' ', 11);

    for (; *name != '\0'; name++) {
        char character = to_upper(*name);

        if (character == '.') {
            if (position == 0 || end == 11 || name[1] == '\0') {
                return false;
            }
            position = 8;
            end = 11;
            continue;
        }

        if (!is_allowed_in_short_name(character) || position == end) {
            return false;
        }
        short_name[position++] = character;
    }

    return position > 0;
}

// Copy the letters that a short name can have, until it is full or at the end.
static size_t copy_letters(uint8_t* to, size_t size, const char* from, const char* end) {
    size_t length = 0;

    for (; from < end && length < size; from++) {
        if (*from != ' ' && *from != '.') {
            to[length++] = is_allowed_in_short_name(to_upper(*from)) ? to_upper(*from) : '_';
        }
    }

    return length;
}

// "My holiday.text" -> "MYHOLI~1TEX", with a number that isn't used yet.
static enum FatResult invent_short_name(struct FatVolume* volume, FatPlace folder, const char* name, uint8_t short_name[11]) {
    uint8_t start[6];
    const char* end = name + strlen(name);
    uint16_t sum = 0;

    for (const char* letter = name; *letter != '\0'; letter++) {
        sum = sum * 31 + *letter;
    }

    while (*name == '.' || *name == ' ') {
        name++;
    }
    const char* dot = end;
    while (dot > name && *dot != '.') {
        dot--;
    }
    if (dot == name) {
        dot = end; // there is nothing after a dot
    }
    memset(short_name, ' ', 11);
    copy_letters(short_name + 8, 3, dot, end);
    size_t length = copy_letters(start, sizeof(start), name, dot);

    for (uint32_t i = 1; i <= MAX_SHORT_NAME_TRIES; i++) {
        struct FatEntry entry;
        char text[13];
        size_t position = length;

        memset(short_name, ' ', 8);
        memcpy(short_name, start, length);
        if (i < 5) {
            short_name[position] = '~';
            short_name[position + 1] = '0' + i;
        } else {
            // With many similar names, counting would take long. So add
            // something that depends on the whole name.
            uint16_t number = sum + i;

            position = length < 2 ? length : 2;
            for (int shift = 12; shift >= 0; shift -= 4) {
                short_name[position++] = "0123456789ABCDEF"[number >> shift & 0xF];
            }
            short_name[position] = '~';
            short_name[position + 1] = '1';
        }

        fat_read_short_name(short_name, text);
        enum FatResult result = find_in_folder(volume, folder, text, &entry);
        if (result != FAT_OK) {
            return result == FAT_NOT_FOUND ? FAT_OK : result;
        }
    }

    return FAT_FULL;
}

static const char* last_part(const char* path) {
    const char* name = path + strlen(path);

    while (name > path && name[-1] != '/') {
        name--;
    }

    return name;
}

bool fat_is_same(const struct FatEntry* a, const struct FatEntry* b) {
    if (a->number != 0 || b->number != 0) {
        return a->number == b->number;
    }
    return first_of(a->folder) == first_of(b->folder) && a->last_index == b->last_index;
}

bool fat_is_same_name(const struct FatEntry* a, const struct FatEntry* b) {
    return fat_is_same(a, b) && first_of(a->folder) == first_of(b->folder) && a->last_index == b->last_index;
}

bool fat_is_in(const struct FatEntry* folder, const struct FatEntry* entry) {
    return entry->number != 0 ? folder->cluster == entry->folder : first_of(folder->cluster) == first_of(entry->folder);
}

// Linux allows nearly everything.
static bool is_good_other_name(const char* name) {
    size_t length = strlen(name);

    if (length == 0 || length >= FAT_NAME_SIZE || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }
    for (; *name != '\0'; name++) {
        if (*name < ' ' || *name > '~') {
            return false;
        }
    }
    return true;
}

// Find the folder a new item would go in, and check its name. The name may be in
// use by what is going to be renamed, if that isn't NULL.
static enum FatResult prepare_create(struct FatVolume* volume, const char* path, const struct FatEntry* renamed, struct NewName* new_name) {
    const char* name = last_part(path);
    char parent_path[FAT_NAME_SIZE];
    size_t parent_length = name - path;
    if (parent_length >= FAT_NAME_SIZE) {
        return FAT_BAD_NAME;
    }
    memcpy(parent_path, path, parent_length);
    parent_path[parent_length] = '\0';

    struct FatEntry entry;
    enum FatResult result = fat_find(volume, parent_path, &entry);
    if (result != FAT_OK) {
        return result;
    }
    if (!entry.is_folder) {
        return FAT_NOT_A_FOLDER;
    }
    if (is_other(volume) && entry.is_read_only) {
        return FAT_READ_ONLY; // such as in a snapshot
    }
    new_name->folder = entry.cluster;
    new_name->parent = entry;
    if (is_other(volume) ? !is_good_other_name(name) : !is_good_name(name)) {
        return FAT_BAD_NAME;
    }

    result = find_in_folder(volume, new_name->folder, name, &entry);
    if (result == FAT_OK && (renamed == NULL || !fat_is_same_name(&entry, renamed))) {
        return FAT_EXISTS;
    }
    if (result != FAT_OK && result != FAT_NOT_FOUND) {
        return result;
    }

    if (volume->is_exfat || is_other(volume)) {
        new_name->long_name = name;
        new_name->num_entries = is_other(volume) ? 1 : exfat_count_entries(name);
        return FAT_OK;
    }

    bool fits = make_short_name(name, new_name->short_name);
    new_name->long_name = fits && !has_capital(name) ? NULL : name;
    new_name->num_entries = 1;
    if (new_name->long_name != NULL) {
        new_name->num_entries += (strlen(name) + LETTERS_PER_PIECE - 1) / LETTERS_PER_PIECE;
    }
    return fits ? FAT_OK : invent_short_name(volume, new_name->folder, name, new_name->short_name);
}

enum FatResult fat_can_create(struct FatVolume* volume, const char* path) {
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    struct NewName name;

    return prepare_create(volume, path, NULL, &name);
}

static bool clear_cluster(struct FatVolume* volume, FatPlace cluster) {
    static const uint8_t zeros[SECTOR_SIZE];

    for (uint32_t i = 0; i < volume->sectors_per_cluster; i++) {
        if (!write_data(volume, fat_cluster_sector(volume, cluster) + i, zeros)) {
            return false;
        }
    }

    return true;
}

// Make the folder of a new name one cluster bigger.
static enum FatResult grow_folder(struct FatVolume* volume, struct NewName* name) {
    if (name->folder == 0 && volume->root_entries > 0) {
        return FAT_FULL; // the FAT16 root folder has a fixed size
    }
    if (!make_chain(volume, &name->folder)) {
        return FAT_DEVICE_ERROR;
    }

    FatPlace last = name->folder == 0 ? volume->root_cluster : name->folder;
    for (uint32_t i = 0; i < most_entries(volume); i++) {
        FatPlace next;

        if (!fat_is_cluster(volume, last)) {
            return FAT_DAMAGED;
        }
        if (!fat_get_next(volume, last, &next)) {
            return FAT_DEVICE_ERROR;
        }
        if (next == END_OF_CHAIN) {
            // clear the cluster before linking it, so old data is never seen
            // as folder entries
            FatPlace added;
            enum FatResult result = add_cluster(volume, 0, &added);

            if (result != FAT_OK) {
                return result;
            }
            if (!clear_cluster(volume, added) || !set_next(volume, last, added)) {
                free_chain(volume, added);
                return FAT_DEVICE_ERROR;
            }

            // exFAT also keeps the size of folders
            if (volume->is_exfat && name->folder != 0) {
                name->parent.cluster = name->folder;
                name->parent.written += cluster_size(volume);
                return exfat_update_entry(volume, &name->parent, CHANGE_PLACE);
            }
            return FAT_OK;
        }
        last = next;
    }

    return FAT_DAMAGED;
}

static void (*listener)(const struct FatVolume* volume, const struct FatNews* news) = NULL;
static void (*place_listener)(const struct FatVolume* volume, const struct FatEntry* entry) = NULL;

void fat_use_listener(void (*function)(const struct FatVolume* volume, const struct FatNews* news)) {
    listener = function;
}

bool fat_has_listener() {
    return listener != NULL;
}

void fat_use_place_listener(void (*function)(const struct FatVolume* volume, const struct FatEntry* entry)) {
    place_listener = function;
}

static void tell(const struct FatVolume* volume, const struct FatNews* news) {
    bool is_new_place = news->change & (FAT_WAS_WRITTEN | FAT_WAS_MOVED | FAT_WAS_ADDED | FAT_WAS_REMOVED);
    const struct FatEntry* places[] = { news->entry, news->moved_to, news->replaced };

    for (int i = 0; i < 3 && is_new_place && place_listener != NULL; i++) {
        if (places[i] != NULL) {
            place_listener(volume, places[i]);
        }
    }
    if (listener != NULL) {
        listener(volume, news);
    }
}

void fat_tell(const struct FatVolume* volume, const struct FatEntry* entry, enum FatChange change) {
    struct FatNews news = { .change = change, .entry = entry };

    tell(volume, &news);
}

static uint32_t (*get_date)() = NULL;

void fat_use_clock(uint32_t (*function)()) {
    get_date = function;
}

uint32_t fat_date_now() {
    return get_date != NULL ? get_date() : DATE_1980_01_01;
}

static void set_changed(uint8_t* data, uint32_t date) {
    set16(data + 22, date & 0xFFFF);
    set16(data + 24, date >> 16);
}

static void fill_entry(uint8_t* data, const uint8_t name[11], uint8_t attributes, uint32_t cluster, uint32_t size) {
    uint32_t date = fat_date_now();

    memset(data, 0, ENTRY_SIZE);
    memcpy(data, name, 11);
    data[11] = attributes;
    set16(data + 14, date & 0xFFFF); // created
    set16(data + 16, date >> 16);
    set16(data + 18, date >> 16); // last opened, which isn't kept up to date
    set16(data + 20, cluster >> 16);
    set_changed(data, date);
    set16(data + 26, cluster & 0xFFFF);
    set32(data + 28, size);
}

// Write piece number 1 or higher of a long name.
static void fill_piece(uint8_t* data, const struct NewName* name, uint32_t number) {
    size_t length = strlen(name->long_name);
    size_t start = (number - 1) * LETTERS_PER_PIECE;

    memset(data, 0, ENTRY_SIZE);
    data[0] = number | (number == name->num_entries - 1 ? 0x40 : 0); // the last one comes first
    data[11] = ATTRIBUTE_LONG_NAME;
    data[13] = short_name_checksum(name->short_name);
    for (size_t i = 0; i < LETTERS_PER_PIECE; i++) {
        size_t position = start + i;
        set16(data + piece_offsets[i], position < length ? name->long_name[position] : position == length ? 0 : 0xFFFF);
    }
}

// Entries after the end marker may be junk. Clear them before using their places,
// and the one after, which becomes the new end.
static enum FatResult move_end(struct FatVolume* volume, FatPlace folder, uint32_t end, uint32_t new_end) {
    for (uint32_t index = end + 1; index <= new_end; index++) {
        uint8_t* data;
        enum FatResult result = fat_load_entry(volume, folder, index, &data);

        if (result == FAT_NOT_FOUND) {
            return FAT_OK; // the folder is exactly full
        }
        if (result == FAT_OK && data[0] != ENTRY_END) {
            data[0] = ENTRY_END;
            result = fat_save_entry(volume);
        }
        if (result != FAT_OK) {
            return result;
        }
    }

    return FAT_OK;
}

// Find free places next to each other. The folder grows if it has to.
static enum FatResult find_room(struct FatVolume* volume, struct NewName* name, uint32_t* first) {
    uint32_t count = name->num_entries;
    uint32_t num_free = 0;
    uint32_t end = most_entries(volume);

    for (uint32_t index = 0; index < most_entries(volume); index++) {
        uint8_t* data;
        enum FatResult result = fat_load_entry(volume, name->folder, index, &data);

        if (result == FAT_NOT_FOUND) {
            result = grow_folder(volume, name);
            if (result == FAT_OK) {
                result = fat_load_entry(volume, name->folder, index, &data);
            }
        }
        if (result != FAT_OK) {
            return result;
        }

        if (data[0] == ENTRY_END && end == most_entries(volume)) {
            end = index;
        }
        bool is_free = volume->is_exfat ? exfat_is_free_entry(data[0]) : data[0] == ENTRY_DELETED;
        num_free = index >= end || is_free ? num_free + 1 : 0;
        if (num_free == count) {
            *first = index + 1 - count;
            return index >= end ? move_end(volume, name->folder, end, index + 1) : FAT_OK;
        }
    }

    return FAT_FULL;
}

// Add a name to its folder. entry says what it is, and becomes the new one. Its date is now
// if it has none.
static enum FatResult add_entry(struct FatVolume* volume, struct NewName* name, struct FatEntry* entry) {
    uint8_t attributes = entry->is_folder ? ATTRIBUTE_FOLDER : ATTRIBUTE_ARCHIVE;
    uint32_t first = 0;
    enum FatResult result = find_room(volume, name, &first);

    if (result != FAT_OK) {
        return result;
    }

    uint32_t last = first + name->num_entries - 1;
    memset(entry->name, 0, sizeof(entry->name));
    memset(entry->short_name, 0, sizeof(entry->short_name));
    if (!volume->is_exfat) {
        fat_read_short_name(name->short_name, entry->short_name);
    }
    if (name->long_name != NULL) {
        memcpy(entry->name, name->long_name, strlen(name->long_name));
    } else {
        memcpy(entry->name, entry->short_name, sizeof(entry->short_name));
    }
    entry->is_read_only = false;
    entry->changed = entry->changed != 0 ? entry->changed : fat_date_now();
    entry->folder = name->folder;
    entry->first_index = first;
    entry->last_index = last;
    if (volume->is_exfat) {
        return exfat_add_entry(volume, entry);
    }

    // The short name comes last. Until it is there, the pieces don't count.
    for (uint32_t index = first; index <= last; index++) {
        uint8_t* data;

        result = fat_load_entry(volume, name->folder, index, &data);
        if (result != FAT_OK) {
            volume->folder_sector = NO_SECTOR; // what wasn't saved doesn't count
            return result;
        }
        if (index < last) {
            fill_piece(data, name, last - index);
        } else {
            fill_entry(data, name->short_name, attributes, entry->cluster, entry->size);
            set_changed(data, entry->changed);
        }

        // save a whole sector at once
        if (index == last || (index + 1) % ENTRIES_PER_SECTOR == 0) {
            result = fat_save_entry(volume);
            if (result == FAT_OK && index < last) {
                result = flush(volume);
            }
            if (result != FAT_OK) {
                return result;
            }
        }
    }

    return FAT_OK;
}

static bool (*get_owner)(uint32_t* user, uint32_t* group) = NULL;

void fat_use_owner(bool (*function)(uint32_t* user, uint32_t* group)) {
    get_owner = function;
}

// Give a name to something new on a drive with another file system.
static enum FatResult make_in_other(struct FatVolume* volume, const struct NewName* name, struct OtherNew new, struct FatEntry* entry) {
    new.has_owner = get_owner != NULL && get_owner(&new.user, &new.group);
    enum FatResult result = volume->other->changes->make(volume, name->folder, name->long_name, &new);

    return result == FAT_OK ? find_in_other(volume, name->folder, name->long_name, entry) : result;
}

enum FatResult fat_make_folder(struct FatVolume* volume, const char* path) {
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    struct NewName name;
    enum FatResult result = prepare_create(volume, path, NULL, &name);

    if (result != FAT_OK) {
        return result;
    }
    if (is_other(volume)) {
        struct FatEntry made;

        result = make_in_other(volume, &name, (struct OtherNew) { .is_folder = true }, &made);
        if (result == FAT_OK) {
            fat_tell(volume, &made, FAT_WAS_ADDED);
        }
        return result;
    }

    FatPlace cluster;
    result = add_cluster(volume, 0, &cluster);
    if (result != FAT_OK) {
        return result;
    }

    // every folder starts with "." (itself) and ".." (its parent), except on exFAT
    uint8_t data[SECTOR_SIZE] = { 0 };
    if (!volume->is_exfat) {
        fill_entry(data, (const uint8_t*) ".          ", ATTRIBUTE_FOLDER, cluster, 0);
        fill_entry(data + ENTRY_SIZE, (const uint8_t*) "..         ", ATTRIBUTE_FOLDER, name.folder, 0);
    }

    struct FatEntry entry = { .is_folder = true, .cluster = cluster, .written = cluster_size(volume) };
    if (!clear_cluster(volume, cluster) || !write_data(volume, fat_cluster_sector(volume, cluster), data)) {
        result = FAT_DEVICE_ERROR;
    } else {
        result = add_entry(volume, &name, &entry);
    }

    if (result != FAT_OK) {
        free_chain(volume, cluster);
        return result;
    }

    fat_tell(volume, &entry, FAT_WAS_ADDED);
    return flush(volume);
}

// ---- Links, owners and permissions ----

static enum FatResult check_labels(const struct FatVolume* volume) {
    return !is_other(volume) || volume->other->changes == NULL ? FAT_NO_LABELS : is_only_read(volume) ? FAT_READ_ONLY : FAT_OK;
}

enum FatResult fat_make_link(struct FatVolume* volume, const char* path, const char* target) {
    struct NewName name;
    struct FatEntry made;
    enum FatResult result = check_labels(volume);

    if (target[0] == '\0') {
        return FAT_NOT_FOUND;
    }
    if (strlen(target) >= FAT_NAME_SIZE) {
        return FAT_BAD_NAME;
    }
    if (result == FAT_OK) {
        result = prepare_create(volume, path, NULL, &name);
    }
    if (result == FAT_OK) {
        result = make_in_other(volume, &name, (struct OtherNew) { .target = target }, &made);
    }
    if (result == FAT_OK) {
        fat_tell(volume, &made, FAT_WAS_ADDED);
    }
    return result;
}

enum FatResult fat_add_name(struct FatVolume* volume, const struct FatEntry* entry, const char* path) {
    struct NewName name;
    struct FatEntry made;
    enum FatResult result = entry->is_folder ? FAT_IS_A_FOLDER : is_kept(volume, entry->cluster) ? FAT_NOT_ALLOWED : check_labels(volume);

    if (result == FAT_OK) {
        result = prepare_create(volume, path, NULL, &name);
    }
    if (result == FAT_OK) {
        result = volume->other->changes->add_name(volume, entry, name.folder, name.long_name);
    }
    if (result == FAT_OK) {
        result = find_in_other(volume, name.folder, name.long_name, &made);
    }
    if (result == FAT_OK) {
        fat_tell(volume, &made, FAT_WAS_ADDED);
    }
    return result;
}

enum FatResult fat_read_link(struct FatVolume* volume, const struct FatEntry* entry, char target[FAT_NAME_SIZE]) {
    uint8_t data[SECTOR_SIZE];
    struct FatFile file;
    uint32_t length;

    target[0] = '\0';
    if (!entry->is_link || entry->size == 0) {
        return FAT_DAMAGED;
    }
    if (entry->size >= FAT_NAME_SIZE) {
        return FAT_TOO_BIG;
    }
    fat_open(volume, entry, &file);
    enum FatResult result = fat_read(&file, data, &length);
    if (result == FAT_OK) {
        memcpy(target, data, length);
        target[length] = '\0';
    }
    return result == FAT_OK && target[0] == '\0' ? FAT_DAMAGED : result;
}

static enum FatResult set_label(struct FatVolume* volume, const struct FatEntry* changed, int change) {
    enum FatResult result = check_labels(volume);

    if (result == FAT_OK) {
        result = volume->other->changes->set_details(volume, changed, change);
    }
    if (result == FAT_OK) {
        fat_tell(volume, changed, FAT_WAS_LABELLED);
    }
    return result;
}

enum FatResult fat_set_mode(struct FatVolume* volume, const struct FatEntry* entry, uint16_t mode) {
    struct FatEntry changed = *entry;

    changed.mode = mode;
    return set_label(volume, &changed, CHANGE_MODE);
}

enum FatResult fat_set_owner(struct FatVolume* volume, const struct FatEntry* entry, uint32_t user, uint32_t group) {
    struct FatEntry changed = *entry;

    changed.user = user;
    changed.group = group;
    return set_label(volume, &changed, CHANGE_OWNER);
}

// ---- Deleting ----

enum FatResult fat_remove(struct FatVolume* volume, const struct FatEntry* entry) {
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    if (entry->is_read_only) {
        return FAT_READ_ONLY;
    }

    if (entry->is_folder) {
        if (entry->cluster == 0) {
            return FAT_NOT_EMPTY; // never remove the root folder
        }

        struct FatEntry child;
        uint32_t index = 0;
        enum FatResult result = fat_next_entry(volume, entry->cluster, &index, &child);

        if (result != FAT_NOT_FOUND) {
            return result == FAT_OK ? FAT_NOT_EMPTY : result;
        }
    }

    // Remove the name first: if the power goes off now, the worst case is some
    // lost space, not a file pointing at clusters that are reused.
    enum FatResult result = fat_remove_name(volume, entry);
    if (result == FAT_OK && is_other(volume)) {
        return volume->other->changes->free(volume, entry->cluster);
    }
    if (result == FAT_OK) {
        result = free_chain(volume, entry->cluster);
    }
    return result == FAT_OK ? flush(volume) : result;
}

static enum FatResult remove_name(struct FatVolume* volume, const struct FatEntry* entry) {
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(volume)) {
        return volume->other->changes->remove_name(volume, entry);
    }
    if (volume->is_exfat) {
        enum FatResult result = exfat_remove_entry(volume, entry);
        return result == FAT_OK ? flush(volume) : result;
    }

    // from the last to the first, so the pieces of a long name are never alone
    // with the wrong short name
    for (uint32_t i = entry->last_index + 1; i > entry->first_index; i--) {
        uint32_t index = i - 1;
        uint8_t* data;
        enum FatResult result = fat_load_entry(volume, entry->folder, index, &data);

        if (result != FAT_OK) {
            volume->folder_sector = NO_SECTOR; // what wasn't saved doesn't count
            return result;
        }
        data[0] = ENTRY_DELETED;

        // save a whole sector at once
        if (index == entry->first_index || index % ENTRIES_PER_SECTOR == 0) {
            result = fat_save_entry(volume);
            if (result != FAT_OK) {
                return result;
            }
        }
    }

    return flush(volume);
}

enum FatResult fat_remove_name(struct FatVolume* volume, const struct FatEntry* entry) {
    enum FatResult result = is_kept(volume, entry->cluster) ? FAT_NOT_ALLOWED : remove_name(volume, entry);

    if (result == FAT_OK) {
        fat_tell(volume, entry, FAT_WAS_REMOVED);
    }
    return result;
}

static void set_place(uint8_t* data, FatPlace place, uint32_t size) {
    set16(data + 20, first_of(place) >> 16);
    set16(data + 26, first_of(place) & 0xFFFF);
    set32(data + 28, size);
}

// Change some things to what is in entry.
static enum FatResult update_entry(struct FatVolume* volume, const struct FatEntry* entry, int changes) {
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(volume)) {
        return volume->other->changes->set_details(volume, entry, changes);
    }
    uint8_t* data;

    if (volume->is_exfat) {
        return exfat_update_entry(volume, entry, changes);
    }

    enum FatResult result = fat_load_entry(volume, entry->folder, entry->last_index, &data);
    if (result != FAT_OK) {
        return result;
    }
    data[11] |= entry->is_folder ? 0 : ATTRIBUTE_ARCHIVE;
    if (changes & CHANGE_READ_ONLY) {
        data[11] = entry->is_read_only ? data[11] | ATTRIBUTE_READ_ONLY : data[11] & ~ATTRIBUTE_READ_ONLY;
    }
    if (changes & CHANGE_DATE) {
        set_changed(data, entry->changed);
    }
    if (changes & CHANGE_PLACE) {
        set_place(data, entry->cluster, entry->size);
    }
    return fat_save_entry(volume);
}

enum FatResult fat_set_read_only(struct FatVolume* volume, const struct FatEntry* entry, bool is_read_only) {
    struct FatEntry changed = *entry;

    changed.is_read_only = is_read_only;
    enum FatResult result = update_entry(volume, &changed, CHANGE_READ_ONLY);
    if (result == FAT_OK) {
        fat_tell(volume, entry, FAT_WAS_LABELLED);
    }
    return result == FAT_OK && !is_other(volume) ? flush(volume) : result;
}

enum FatResult fat_set_date(struct FatVolume* volume, const struct FatEntry* entry, uint32_t date) {
    struct FatEntry changed = *entry;

    if (entry->is_folder && entry->cluster == 0 && !entry->has_access) {
        return FAT_OK; // the root folder has none
    }
    changed.changed = date;
    enum FatResult result = update_entry(volume, &changed, CHANGE_DATE);
    if (result == FAT_OK) {
        fat_tell(volume, entry, FAT_WAS_LABELLED);
    }
    return result == FAT_OK && !is_other(volume) ? flush(volume) : result;
}

// ---- Files ----

enum FatResult fat_rewrite_sector(struct FatVolume* volume, const struct FatEntry* entry, const uint8_t data[SECTOR_SIZE]) {
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(volume)) {
        FatPlace place = entry->cluster;
        enum FatResult result = entry->is_folder || entry->size != SECTOR_SIZE ? FAT_DAMAGED : volume->other->changes->write(volume, &place, 0, 1, data);

        if (result == FAT_OK) {
            result = volume->other->changes->save(volume, place, SECTOR_SIZE, fat_date_now());
        }
        return result == FAT_OK ? volume->other->changes->commit(volume) : result;
    }
    if (entry->is_folder || entry->size != SECTOR_SIZE || entry->written != SECTOR_SIZE || !fat_is_cluster(volume, entry->cluster)) {
        return FAT_DAMAGED;
    }
    return write_data(volume, fat_cluster_sector(volume, entry->cluster), data) ? flush(volume) : FAT_DEVICE_ERROR;
}

void fat_open(struct FatVolume* volume, const struct FatEntry* entry, struct FatFile* file) {
    file->volume = volume;
    file->first_cluster = entry->cluster;
    file->cluster = entry->cluster;
    file->position = 0;
    file->size = entry->size;
    file->written = entry->written;
}

uint64_t fat_most_size(const struct FatVolume* volume) {
    if (is_other(volume)) {
        return volume->num_sectors * SECTOR_SIZE;
    }
    return volume->is_exfat ? (uint64_t) volume->num_clusters * volume->sectors_per_cluster * SECTOR_SIZE : UINT32_MAX;
}

// exFAT can make a file bigger without writing anything there. What the drive has in that
// place is junk.
static void clear_unwritten(uint8_t data[SECTOR_SIZE], uint64_t position, uint64_t written) {
    if (position + SECTOR_SIZE > written) {
        uint32_t good = written > position ? written - position : 0;

        memset(data + good, 0, SECTOR_SIZE - good);
    }
}

enum FatResult fat_read(struct FatFile* file, uint8_t data[SECTOR_SIZE], uint32_t* length) {
    struct FatVolume* volume = file->volume;
    uint64_t left = file->size - file->position;

    *length = 0;
    if (left == 0) {
        return FAT_OK;
    }

    if (is_other(volume)) {
        enum FatResult result = volume->other->read(volume, file->first_cluster, file->position / SECTOR_SIZE, 1, data);
        if (result == FAT_OK) {
            *length = left < SECTOR_SIZE ? left : SECTOR_SIZE;
            file->position += *length;
        }
        return result;
    }

    uint32_t offset = file->position % cluster_size(volume);
    if (file->position > 0 && offset == 0 && !fat_get_next(volume, file->cluster, &file->cluster)) {
        return FAT_DEVICE_ERROR;
    }

    if (!fat_is_cluster(volume, file->cluster)) {
        return FAT_DAMAGED;
    }

    if (!volume->device->read(volume->device, fat_cluster_sector(volume, file->cluster) + offset / SECTOR_SIZE, data)) {
        return FAT_DEVICE_ERROR;
    }

    clear_unwritten(data, file->position, file->written);
    *length = left < SECTOR_SIZE ? left : SECTOR_SIZE;
    file->position += *length;
    return FAT_OK;
}

void fat_create(struct FatVolume* volume, struct FatFile* file) {
    memset(file, 0, sizeof(*file));
    file->volume = volume;
}

// Write what fits in one cluster, and say how much that was.
static enum FatResult write_some(struct FatFile* file, const uint8_t* data, uint32_t length, uint32_t* done) {
    struct FatVolume* volume = file->volume;
    uint32_t offset = file->size % cluster_size(volume);
    uint32_t count = length / SECTOR_SIZE;

    if (offset == 0) {
        enum FatResult result = add_cluster(volume, file->cluster, &file->cluster);
        if (result != FAT_OK) {
            return result;
        }
        if (file->first_cluster == 0) {
            file->first_cluster = file->cluster;
            volume->num_unfinished++;
        }
    }

    // don't leave junk after the end of the file
    uint8_t padded[SECTOR_SIZE] = { 0 };
    *done = length;
    if (count == 0) {
        memcpy(padded, data, length);
        data = padded;
        count = 1;
    } else {
        uint32_t room = (cluster_size(volume) - offset) / SECTOR_SIZE;

        count = count < room ? count : room;
        count = count < BLOCK_MOST_SECTORS ? count : BLOCK_MOST_SECTORS;
        *done = count * SECTOR_SIZE;
    }

    if (!write_data_many(volume, fat_cluster_sector(volume, file->cluster) + offset / SECTOR_SIZE, count, data)) {
        return FAT_DEVICE_ERROR;
    }

    file->size += *done;
    return FAT_OK;
}

// The same for other file systems. Only the last part is shorter than a sector.
static enum FatResult write_to_other(struct FatFile* file, const uint8_t* data, uint32_t length) {
    struct FatVolume* volume = file->volume;
    uint32_t whole = length / SECTOR_SIZE;
    uint64_t sector = file->size / SECTOR_SIZE;
    enum FatResult result = FAT_OK;
    bool is_new = file->first_cluster == 0;

    if (whole > 0) {
        result = volume->other->changes->write(volume, &file->first_cluster, sector, whole, data);
    }
    if (result == FAT_OK && length % SECTOR_SIZE != 0) {
        uint8_t padded[SECTOR_SIZE] = { 0 };

        memcpy(padded, data + whole * SECTOR_SIZE, length % SECTOR_SIZE);
        result = volume->other->changes->write(volume, &file->first_cluster, sector + whole, 1, padded);
    }
    if (is_new && file->first_cluster != 0) {
        volume->num_unfinished++;
    }
    if (is_new) {
        file->is_program = (length >= 4 && memcmp(data, "\x7F" "ELF", 4) == 0) || (length >= 2 && memcmp(data, "#!", 2) == 0);
    }
    file->size += result == FAT_OK ? length : 0;
    return result;
}

enum FatResult fat_write_many(struct FatFile* file, const uint8_t* data, uint32_t length) {
    const struct FatVolume* volume = file->volume;

    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    if (length > fat_most_size(volume) || file->size > fat_most_size(volume) - length) {
        return volume->is_exfat || is_other(volume) ? FAT_FULL : FAT_TOO_BIG;
    }
    if (is_other(volume)) {
        return write_to_other(file, data, length);
    }

    while (length > 0) {
        uint32_t done;
        enum FatResult result = write_some(file, data, length, &done);

        if (result != FAT_OK) {
            return result;
        }
        data += done;
        length -= done;
    }
    return FAT_OK;
}

enum FatResult fat_write(struct FatFile* file, const uint8_t data[SECTOR_SIZE], uint32_t length) {
    return fat_write_many(file, data, length);
}

// Folf-OS looks into a file to see if it is a program, but programs for Linux ask who may run it.
static enum FatResult let_run(struct FatVolume* volume, struct FatEntry* entry) {
    entry->mode |= 0111;
    return volume->other->changes->set_details(volume, entry, CHANGE_MODE);
}

enum FatResult fat_finish(struct FatFile* file, const char* path) {
    if (is_only_read(file->volume)) {
        return FAT_READ_ONLY;
    }
    struct NewName name;
    enum FatResult result = prepare_create(file->volume, path, NULL, &name);
    bool is_in_other = is_other(file->volume);

    if (result == FAT_OK && is_in_other && file->first_cluster != 0) {
        result = file->volume->other->changes->save(file->volume, file->first_cluster, file->size, fat_date_now());
    } else if (result == FAT_OK && !is_in_other) {
        // the data must be on the disk before the name that points to it
        result = flush(file->volume);
    }
    if (result == FAT_OK) {
        struct FatEntry entry = { .cluster = file->first_cluster, .size = file->size, .written = file->size };

        result = is_in_other ? make_in_other(file->volume, &name, (struct OtherNew) { .place = file->first_cluster }, &entry) : add_entry(file->volume, &name, &entry);
        if (result == FAT_OK && is_in_other && file->is_program) {
            result = let_run(file->volume, &entry);
        }
        if (result == FAT_OK) {
            fat_tell(file->volume, &entry, FAT_WAS_ADDED);
            if (file->size > 0) { // everything was written already
                fat_tell(file->volume, &entry, FAT_WAS_WRITTEN);
                fat_tell(file->volume, &entry, FAT_WRITER_CLOSED);
            }
        }
    }

    if (result == FAT_OK && !is_in_other) {
        result = flush(file->volume);
    }
    if (result == FAT_OK && file->first_cluster != 0) {
        file->volume->num_unfinished--;
    }
    return result;
}

void fat_cancel(struct FatFile* file) {
    if (is_only_read(file->volume)) {
        return; // nothing was written
    }
    if (!is_other(file->volume)) {
        free_chain(file->volume, file->first_cluster);
        flush(file->volume);
    } else if (file->first_cluster != 0) {
        file->volume->other->changes->free(file->volume, file->first_cluster);
    }
    if (file->first_cluster != 0) {
        file->volume->num_unfinished--;
    }
    file->first_cluster = 0;
}

enum FatResult fat_write_whole(struct FatVolume* volume, const char* path, const uint8_t* data, uint32_t size) {
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    struct FatFile file;

    fat_create(volume, &file);
    enum FatResult result = fat_write_many(&file, data, size);
    if (result == FAT_OK) {
        result = fat_finish(&file, path);
    }
    if (result != FAT_OK) {
        fat_cancel(&file);
    }

    return result;
}

// ---- Files that change in place ----

struct FatChain fat_chain_start(struct FatVolume* volume, const struct FatEntry* entry) {
    return (struct FatChain) { .volume = volume, .first_cluster = entry->cluster, .written = volume->is_exfat ? entry->written : UINT64_MAX };
}

// Go to the cluster that has a sector. Missing clusters are added if asked.
static enum FatResult move_to(struct FatChain* chain, uint64_t sector, bool can_grow) {
    struct FatVolume* volume = chain->volume;
    uint64_t wanted = sector / volume->sectors_per_cluster;

    if (chain->first_cluster == 0) {
        enum FatResult result = can_grow ? add_cluster(volume, 0, &chain->first_cluster) : FAT_DAMAGED;
        if (result != FAT_OK) {
            return result;
        }
        chain->cluster = 0;
    }
    if (chain->cluster == 0 || chain->number > wanted) {
        chain->cluster = chain->first_cluster;
        chain->number = 0;
    }
    if (!fat_is_cluster(volume, chain->cluster)) {
        return FAT_DAMAGED;
    }

    while (chain->number < wanted) {
        FatPlace next;

        if (!fat_get_next(volume, chain->cluster, &next)) {
            return FAT_DEVICE_ERROR;
        }
        if (next == END_OF_CHAIN && can_grow) {
            if (!make_chain(volume, &chain->first_cluster)) {
                return FAT_DEVICE_ERROR;
            }
            chain->cluster = first_of(chain->cluster);
            enum FatResult result = add_cluster(volume, chain->cluster, &next);
            if (result != FAT_OK) {
                return result;
            }
        }
        if (!fat_is_cluster(volume, next)) {
            return FAT_DAMAGED;
        }
        chain->cluster = next;
        chain->number++;
    }

    return FAT_OK;
}

static uint64_t chain_sector(struct FatChain* chain, uint64_t sector) {
    return fat_cluster_sector(chain->volume, chain->cluster) + sector % chain->volume->sectors_per_cluster;
}

enum FatResult fat_chain_read(struct FatChain* chain, uint64_t sector, uint8_t data[SECTOR_SIZE]) {
    struct BlockDevice* device = chain->volume->device;

    if (is_other(chain->volume)) {
        return chain->volume->other->read(chain->volume, chain->first_cluster, sector, 1, data);
    }
    enum FatResult result = move_to(chain, sector, false);

    if (result != FAT_OK) {
        return result;
    }
    if (!device->read(device, chain_sector(chain, sector), data)) {
        return FAT_DEVICE_ERROR;
    }
    clear_unwritten(data, sector * SECTOR_SIZE, chain->written);
    return FAT_OK;
}

// How many sectors are next to each other on the disk from here, up to count and the most that
// a disk does at once.
static enum FatResult count_together(struct FatChain* chain, uint64_t sector, uint32_t count, uint64_t* start, uint32_t* length) {
    enum FatResult result = move_to(chain, sector, false);

    if (result != FAT_OK) {
        return result;
    }
    *start = chain_sector(chain, sector);
    *length = 1;
    while (*length < count && *length < BLOCK_MOST_SECTORS) {
        result = move_to(chain, sector + *length, false);
        if (result != FAT_OK) {
            return result;
        }
        if (chain_sector(chain, sector + *length) != *start + *length) {
            break;
        }
        (*length)++;
    }
    return FAT_OK;
}

enum FatResult fat_chain_find(struct FatChain* chain, uint64_t sector, uint32_t count, uint64_t* start, uint32_t* length) {
    if (!is_other(chain->volume)) {
        return count_together(chain, sector, count, start, length);
    }
    struct OtherPiece piece = { 0 };
    enum FatResult result = chain->volume->other->find_piece(chain->volume, chain->first_cluster, sector * SECTOR_SIZE, &piece);

    if (result != FAT_OK) {
        return result;
    }
    uint64_t sectors = piece.length / SECTOR_SIZE;
    bool is_on_disk = piece.data == NULL && piece.place != 0 && piece.place % SECTOR_SIZE == 0 && sectors > 0;
    *start = is_on_disk ? chain->volume->start + piece.place / SECTOR_SIZE : 0;
    *length = sectors == 0 ? 1 : sectors < count ? sectors : count;
    return FAT_OK;
}

enum FatResult fat_leave_out_sums(struct FatVolume* volume, const struct FatEntry* entry) {
    return is_other(volume) ? update_entry(volume, entry, CHANGE_NO_SUMS) : FAT_OK;
}

enum FatResult fat_chain_read_many(struct FatChain* chain, uint64_t sector, uint32_t count, uint8_t* data) {
    struct BlockDevice* device = chain->volume->device;

    if (is_other(chain->volume)) {
        return chain->volume->other->read(chain->volume, chain->first_cluster, sector, count, data);
    }
    while (count > 0) {
        uint64_t start;
        uint32_t length;
        enum FatResult result = count_together(chain, sector, device->read_many != NULL ? count : 1, &start, &length);

        if (result != FAT_OK) {
            return result;
        }
        if (!(length == 1 ? device->read(device, start, data) : device->read_many(device, start, length, data))) {
            return FAT_DEVICE_ERROR;
        }
        for (uint32_t i = 0; i < length; i++) {
            clear_unwritten(data + i * SECTOR_SIZE, (sector + i) * SECTOR_SIZE, chain->written);
        }
        sector += length;
        count -= length;
        data += length * SECTOR_SIZE;
    }

    return FAT_OK;
}

static enum FatResult write_sectors(struct FatChain* chain, uint64_t sector, uint32_t count, const uint8_t* data) {
    while (count > 0) {
        uint64_t start;
        uint32_t length;
        enum FatResult result = count_together(chain, sector, count, &start, &length);

        if (result != FAT_OK) {
            return result;
        }
        if (!write_data_many(chain->volume, start, length, data)) {
            return FAT_DEVICE_ERROR;
        }
        sector += length;
        count -= length;
        data += length * SECTOR_SIZE;
        if (chain->written < sector * SECTOR_SIZE) {
            chain->written = sector * SECTOR_SIZE;
        }
    }
    return FAT_OK;
}

enum FatResult fat_chain_write_many(struct FatChain* chain, uint64_t sector, uint32_t count, const uint8_t* data) {
    if (is_kept(chain->volume, chain->first_cluster)) {
        return FAT_NOT_ALLOWED;
    }
    if (is_only_read(chain->volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(chain->volume)) {
        return chain->volume->other->changes->write(chain->volume, &chain->first_cluster, sector, count, data);
    }
    // there can't be a gap, so write the zeros that were only promised
    while (chain->written < sector * SECTOR_SIZE) {
        uint8_t before[SECTOR_SIZE];
        uint64_t number = chain->written / SECTOR_SIZE;
        enum FatResult result = fat_chain_read(chain, number, before);

        if (result == FAT_OK) {
            result = write_sectors(chain, number, 1, before);
        }
        if (result != FAT_OK) {
            return result;
        }
    }

    return write_sectors(chain, sector, count, data);
}

enum FatResult fat_chain_write(struct FatChain* chain, uint64_t sector, const uint8_t data[SECTOR_SIZE]) {
    return fat_chain_write_many(chain, sector, 1, data);
}

enum FatResult fat_chain_reserve(struct FatChain* chain, uint64_t sector) {
    if (is_kept(chain->volume, chain->first_cluster)) {
        return FAT_NOT_ALLOWED;
    }
    if (is_only_read(chain->volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(chain->volume)) {
        return chain->volume->other->changes->reserve(chain->volume, chain->first_cluster, sector);
    }
    return move_to(chain, sector, true);
}

enum FatResult fat_chain_free(struct FatChain* chain) {
    if (is_kept(chain->volume, chain->first_cluster)) {
        return FAT_NOT_ALLOWED;
    }
    if (is_only_read(chain->volume)) {
        return FAT_READ_ONLY;
    }
    return is_other(chain->volume) ? chain->volume->other->changes->free(chain->volume, chain->first_cluster) : fat_chain_cut(chain, 0);
}

enum FatResult fat_chain_cut(struct FatChain* chain, uint64_t num_sectors) {
    if (is_kept(chain->volume, chain->first_cluster)) {
        return FAT_NOT_ALLOWED;
    }
    if (is_only_read(chain->volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(chain->volume)) {
        return chain->volume->other->changes->cut(chain->volume, chain->first_cluster, num_sectors);
    }
    struct FatVolume* volume = chain->volume;
    FatPlace rest = chain->first_cluster;

    if (rest == 0) {
        return FAT_OK;
    }

    if (num_sectors == 0) {
        chain->first_cluster = 0;
        chain->cluster = 0;
    } else if (run_of(rest) > 0) {
        uint64_t kept = (num_sectors - 1) / volume->sectors_per_cluster + 1;

        if (kept >= run_of(rest)) {
            return FAT_OK;
        }
        chain->first_cluster = make_run(first_of(rest), kept);
        chain->cluster = 0;
        rest = make_run(first_of(rest) + kept, run_of(rest) - kept);
    } else {
        enum FatResult result = move_to(chain, num_sectors - 1, false);
        if (result != FAT_OK) {
            return result;
        }
        if (!fat_get_next(volume, chain->cluster, &rest)) {
            return FAT_DEVICE_ERROR;
        }
        if (rest == END_OF_CHAIN) {
            return FAT_OK;
        }
        if (!set_next(volume, chain->cluster, END_OF_CHAIN)) {
            return FAT_DEVICE_ERROR;
        }
    }

    enum FatResult result = free_chain(volume, rest);
    return result == FAT_OK ? flush(volume) : result;
}

enum FatResult fat_save_file(struct FatVolume* volume, struct FatEntry* entry, FatPlace cluster, uint64_t size) {
    if (is_kept(volume, entry->cluster)) {
        return FAT_NOT_ALLOWED;
    }
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(volume)) {
        enum FatResult problem = volume->other->changes->save(volume, entry->cluster, size, entry->changed);

        entry->size = problem == FAT_OK ? size : entry->size;
        return problem;
    }
    struct FatEntry changed = *entry;
    enum FatResult result = flush(volume); // the data first, as in fat_finish

    changed.cluster = cluster;
    changed.size = size;
    if (result == FAT_OK) {
        result = update_entry(volume, &changed, CHANGE_DATE | CHANGE_PLACE);
    }
    if (result != FAT_OK) {
        return result;
    }

    *entry = changed;
    return flush(volume);
}

static enum FatResult rename_in_other(struct FatVolume* volume, struct FatEntry* entry, const char* path, const struct FatEntry* replaced) {
    struct FatEntry old = *entry;
    struct FatNews news = { FAT_WAS_MOVED, &old, entry, replaced };
    struct NewName name;
    enum FatResult result = prepare_create(volume, path, replaced != NULL ? replaced : entry, &name);

    if (result == FAT_OK) {
        result = volume->other->changes->rename(volume, entry, name.folder, name.long_name, replaced);
    }
    if (result == FAT_OK) {
        result = find_in_other(volume, name.folder, name.long_name, entry);
    }
    if (result == FAT_OK) {
        tell(volume, &news);
    }
    return result;
}

enum FatResult fat_rename(struct FatVolume* volume, struct FatEntry* entry, const char* path, const struct FatEntry* replaced) {
    if (is_kept(volume, entry->cluster) || (replaced != NULL && is_kept(volume, replaced->cluster))) {
        return FAT_NOT_ALLOWED;
    }
    if (is_only_read(volume)) {
        return FAT_READ_ONLY;
    }
    if (is_other(volume)) {
        return rename_in_other(volume, entry, path, replaced);
    }
    struct FatEntry renamed = replaced != NULL ? *replaced : *entry;
    enum FatResult result;

    // If the power goes off in the middle, the file has both names. That is
    // better than none.
    if (replaced != NULL) {
        renamed.cluster = entry->cluster;
        renamed.size = entry->size;
        renamed.written = entry->written;
        renamed.changed = entry->changed;
        result = update_entry(volume, &renamed, CHANGE_DATE | CHANGE_PLACE);
    } else {
        struct NewName name;

        result = prepare_create(volume, path, entry, &name);
        if (result == FAT_OK && entry->is_folder && first_of(name.folder) != first_of(entry->folder)) {
            result = FAT_NOT_ALLOWED; // it also contains where its parent is
        }
        if (result == FAT_OK) {
            result = add_entry(volume, &name, &renamed);
        }
    }
    if (result == FAT_OK) {
        result = flush(volume);
    }
    if (result == FAT_OK) {
        struct FatEntry old = *entry;
        struct FatNews news = { FAT_WAS_MOVED, &old, &renamed, replaced };

        result = remove_name(volume, entry);
        *entry = renamed;
        if (result == FAT_OK) {
            tell(volume, &news);
        }
    }

    return result;
}

// ---- Whole drives ----

#define CLEAR_SECTORS 16 // at once

bool fat_mount(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors) {
    uint8_t boot[SECTOR_SIZE];

    if (num_sectors == 0 || start >= device->num_sectors || !device->read(device, start, boot)) {
        return false;
    }

    if (memcmp(boot + 3, "EXFAT   ", 8) == 0) {
        return exfat_mount(volume, device, start, num_sectors);
    }

    uint32_t sectors_per_cluster = boot[13];
    uint32_t reserved = get16(boot + 14);
    uint32_t num_fats = boot[16];
    uint32_t root_entries = get16(boot + 17);
    uint32_t total = get16(boot + 19) != 0 ? get16(boot + 19) : get32(boot + 32);
    uint32_t sectors_per_fat = get16(boot + 22) != 0 ? get16(boot + 22) : get32(boot + 36);

    if (boot[510] != 0x55 || boot[511] != 0xAA || get16(boot + 11) != SECTOR_SIZE) {
        return false;
    }
    if (sectors_per_cluster == 0 || (sectors_per_cluster & (sectors_per_cluster - 1)) != 0) {
        return false;
    }
    if (reserved == 0 || num_fats == 0 || num_fats > 2 || sectors_per_fat == 0) {
        return false;
    }
    if (total > num_sectors || total > device->num_sectors - start) {
        return false;
    }

    uint64_t root_sectors = (root_entries * ENTRY_SIZE + SECTOR_SIZE - 1) / SECTOR_SIZE;
    uint64_t before_data = reserved + (uint64_t) num_fats * sectors_per_fat + root_sectors;
    if (before_data >= total) {
        return false;
    }

    // the number of clusters decides the type; fewer than 4085 is FAT12
    uint32_t num_clusters = (total - before_data) / sectors_per_cluster;
    if (num_clusters < 4085 || num_clusters >= MOST_CLUSTERS) {
        return false;
    }

    memset(volume, 0, sizeof(*volume));
    volume->device = device;
    volume->start = start;
    volume->is_fat32 = num_clusters >= 65525;
    volume->stays_dirty = *find_flag(volume, boot) & flag_of(volume);
    volume->sectors_per_cluster = sectors_per_cluster;
    volume->num_clusters = num_clusters;
    volume->num_fats = num_fats;
    volume->sectors_per_fat = sectors_per_fat;
    volume->fat_start = start + reserved;
    volume->root_start = volume->fat_start + (uint64_t) num_fats * sectors_per_fat;
    volume->root_entries = root_entries;
    volume->data_start = start + before_data;
    volume->next_free = 2;
    volume->fat_sector = NO_SECTOR;
    volume->folder_sector = NO_SECTOR;

    // the table must be big enough for every cluster
    uint64_t table_size = ((uint64_t) num_clusters + 2) * (volume->is_fat32 ? 4 : 2);
    if (table_size > (uint64_t) sectors_per_fat * SECTOR_SIZE) {
        return false;
    }

    if (volume->is_fat32) {
        volume->root_cluster = get32(boot + 44);

        // Bit 7 means only one copy of the table is in use. That is very
        // rare, so don't risk writing to such a disk.
        if (root_entries != 0 || !fat_is_cluster(volume, volume->root_cluster) || (get16(boot + 40) & 0x80)) {
            return false;
        }

        uint32_t info = get16(boot + 48);
        if (info != 0 && info < reserved) {
            volume->info_sector = start + info;
        }
    } else if (root_entries == 0) {
        return false;
    }

    return true;
}

bool fat_clear(struct BlockDevice* device, uint64_t sector, uint64_t count) {
    static const uint8_t zeros[CLEAR_SECTORS * SECTOR_SIZE];

    while (count > 0) {
        uint32_t now = device->write_many == NULL ? 1 : count < CLEAR_SECTORS ? count : CLEAR_SECTORS;

        if (!(now == 1 ? device->write(device, sector, zeros) : device->write_many(device, sector, now, zeros))) {
            return false;
        }
        sector += now;
        count -= now;
    }
    return true;
}

bool fat_format(struct BlockDevice* device, uint64_t start, uint32_t num_sectors) {
    if (num_sectors < FAT_MIN_SECTORS || start + num_sectors > device->num_sectors) {
        return false;
    }

    // FAT16 up to 512 MB, then FAT32. FAT16 can't have more than 65524
    // clusters, so make them bigger until there are few enough.
    bool is_fat32 = num_sectors > FAT16_MOST_SECTORS;
    uint32_t sectors_per_cluster = 1;
    if (is_fat32) {
        sectors_per_cluster = num_sectors <= 16 * 1024 * 1024 ? 8
            : num_sectors <= 32 * 1024 * 1024 ? 16
            : num_sectors <= 64 * 1024 * 1024 ? 32
            : 64;
    } else {
        while (num_sectors / sectors_per_cluster > 65500) {
            sectors_per_cluster *= 2;
        }
    }

    uint32_t reserved = is_fat32 ? 32 : 1;
    uint32_t root_entries = is_fat32 ? 0 : 512;
    uint32_t entries_per_sector = is_fat32 ? 128 : 256;
    uint32_t sectors_per_fat = (num_sectors / sectors_per_cluster + 2) / entries_per_sector + 1;
    uint32_t before_data = reserved + 2 * sectors_per_fat + root_entries / ENTRIES_PER_SECTOR;
    uint8_t data[SECTOR_SIZE] = { 0 };

    // Clear everything before the files, and the FAT32 root folder after it.
    // The boot sector is written last, so a half-done format can't be used.
    if (!fat_clear(device, start, before_data + (is_fat32 ? sectors_per_cluster : 0))) {
        return false;
    }

    // the first two table entries are reserved, and FAT32 has its root folder
    // in cluster 2
    if (is_fat32) {
        set32(data, 0x0FFFFFF8);
        set32(data + 4, 0x0FFFFFFF);
        set32(data + 8, 0x0FFFFFFF);
    } else {
        set32(data, 0xFFFFFFF8);
    }
    if (!device->write(device, start + reserved, data) || !device->write(device, start + reserved + sectors_per_fat, data)) {
        return false;
    }

    if (is_fat32) {
        memset(data, 0, SECTOR_SIZE);
        set32(data, 0x41615252);
        set32(data + 484, 0x61417272);
        set32(data + 488, 0xFFFFFFFF); // number of free clusters: unknown
        set32(data + 492, 0xFFFFFFFF);
        set16(data + 510, 0xAA55);
        if (!device->write(device, start + 1, data) || !device->write(device, start + 7, data)) {
            return false;
        }
    }

    memset(data, 0, SECTOR_SIZE);
    memcpy(data, is_fat32 ? "\xEB\x58\x90" "FOLF OS " : "\xEB\x3C\x90" "FOLF OS ", 11);
    set16(data + 11, SECTOR_SIZE);
    data[13] = sectors_per_cluster;
    set16(data + 14, reserved);
    data[16] = 2; // copies of the table
    set16(data + 17, root_entries);
    if (num_sectors < 65536) {
        set16(data + 19, num_sectors);
    } else {
        set32(data + 32, num_sectors);
    }
    data[21] = 0xF8; // hard disk
    set16(data + 24, 63);
    set16(data + 26, 255);
    set32(data + 28, start);

    // the last part of the header is in a different place on FAT32
    uint8_t* end = data + 36;
    if (is_fat32) {
        set32(data + 36, sectors_per_fat);
        set32(data + 44, 2); // root folder cluster
        set16(data + 48, 1); // free cluster information
        set16(data + 50, 6); // copy of this sector
        end = data + 64;
    } else {
        set16(data + 22, sectors_per_fat);
    }
    end[0] = 0x80;
    end[2] = 0x29;
    set32(end + 3, 0xF01F05);
    memcpy(end + 7, is_fat32 ? "FOLF OS    FAT32   " : "FOLF OS    FAT16   ", 19);
    set16(data + 510, 0xAA55);

    if (is_fat32 && !device->write(device, start + 6, data)) {
        return false;
    }

    return device->write(device, start, data) && device->flush(device);
}
