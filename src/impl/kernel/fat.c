#include "fat.h"
#include "string.h"

#include <stddef.h>

#define NO_SECTOR UINT64_MAX
#define ENTRY_SIZE 32
#define ENTRIES_PER_SECTOR (SECTOR_SIZE / ENTRY_SIZE)
#define MAX_FOLDER_ENTRIES 65536
#define END_OF_CHAIN 0x0FFFFFFF

#define ENTRY_END 0x00
#define ENTRY_DELETED 0xE5

#define ATTRIBUTE_READ_ONLY 0x01
#define ATTRIBUTE_LABEL 0x08
#define ATTRIBUTE_FOLDER 0x10
#define ATTRIBUTE_ARCHIVE 0x20
#define ATTRIBUTE_LONG_NAME 0x0F

#define DATE_1980_01_01 0x00210000

#define LETTERS_PER_PIECE 13 // of a long name
#define MAX_SHORT_NAME_TRIES 1000

static uint16_t get16(const uint8_t* data) {
    return data[0] | data[1] << 8;
}

static uint32_t get32(const uint8_t* data) {
    return get16(data) | (uint32_t) get16(data + 2) << 16;
}

static void set16(uint8_t* data, uint16_t value) {
    data[0] = value & 0xFF;
    data[1] = value >> 8;
}

static void set32(uint8_t* data, uint32_t value) {
    set16(data, value & 0xFFFF);
    set16(data + 2, value >> 16);
}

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
    }

    return "unknown error";
}

// ---- Clusters and the file allocation table ----

static bool is_cluster(struct FatVolume* volume, uint32_t cluster) {
    return cluster >= 2 && cluster < volume->num_clusters + 2;
}

static uint64_t cluster_sector(struct FatVolume* volume, uint32_t cluster) {
    return volume->data_start + (uint64_t) (cluster - 2) * volume->sectors_per_cluster;
}

static uint32_t cluster_size(struct FatVolume* volume) {
    return volume->sectors_per_cluster * SECTOR_SIZE;
}

static bool write_data(struct FatVolume* volume, uint64_t sector, const void* data) {
    // the sector may have belonged to a folder before
    if (volume->folder_sector == sector) {
        volume->folder_sector = NO_SECTOR;
    }

    return volume->device->write(volume->device, sector, data);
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

// Get the cluster after this one: 0 means free, END_OF_CHAIN means the end.
static bool get_next(struct FatVolume* volume, uint32_t cluster, uint32_t* next) {
    uint32_t size = volume->is_fat32 ? 4 : 2;
    uint32_t offset = cluster * size;

    if (!load_fat(volume, offset / SECTOR_SIZE)) {
        return false;
    }

    uint8_t* data = volume->fat_cache + offset % SECTOR_SIZE;
    if (volume->is_fat32) {
        *next = get32(data) & 0x0FFFFFFF;
        if (*next >= 0x0FFFFFF8) {
            *next = END_OF_CHAIN;
        }
    } else {
        *next = get16(data);
        if (*next >= 0xFFF8) {
            *next = END_OF_CHAIN;
        }
    }

    return true;
}

static bool set_next(struct FatVolume* volume, uint32_t cluster, uint32_t next) {
    uint32_t size = volume->is_fat32 ? 4 : 2;
    uint32_t offset = cluster * size;

    if (!load_fat(volume, offset / SECTOR_SIZE)) {
        return false;
    }

    uint8_t* data = volume->fat_cache + offset % SECTOR_SIZE;
    if (volume->is_fat32) {
        // the top 4 bits are reserved and must not change
        set32(data, (get32(data) & 0xF0000000) | next);
    } else {
        set16(data, next & 0xFFFF);
    }

    for (uint32_t i = 0; i < volume->num_fats; i++) {
        uint64_t sector = volume->fat_start + (uint64_t) i * volume->sectors_per_fat + volume->fat_sector;

        if (!volume->device->write(volume->device, sector, volume->fat_cache)) {
            volume->fat_sector = NO_SECTOR;
            return false;
        }
    }

    return true;
}

enum FatResult fat_count_free(struct FatVolume* volume, uint32_t* start, uint32_t count, uint32_t* num_free) {
    for (; count > 0 && is_cluster(volume, *start); count--) {
        uint32_t next;

        if (!get_next(volume, *start, &next)) {
            return FAT_DEVICE_ERROR;
        }
        *num_free += next == 0;
        (*start)++;
    }
    if (!is_cluster(volume, *start)) {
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

// Take a free cluster and add it after another one (0 to start a new chain).
static enum FatResult add_cluster(struct FatVolume* volume, uint32_t previous, uint32_t* added) {
    if (!clear_free_count(volume)) {
        return FAT_DEVICE_ERROR;
    }

    for (uint32_t i = 0; i < volume->num_clusters; i++) {
        uint32_t cluster = 2 + (volume->next_free - 2 + i) % volume->num_clusters;
        uint32_t next;

        if (!get_next(volume, cluster, &next)) {
            return FAT_DEVICE_ERROR;
        }

        if (next != 0) {
            continue;
        }

        if (!set_next(volume, cluster, END_OF_CHAIN)) {
            return FAT_DEVICE_ERROR;
        }

        if (previous != 0 && !set_next(volume, previous, cluster)) {
            set_next(volume, cluster, 0);
            return FAT_DEVICE_ERROR;
        }

        volume->next_free = 2 + (cluster - 1) % volume->num_clusters;
        *added = cluster;
        return FAT_OK;
    }

    return FAT_FULL;
}

static enum FatResult free_chain(struct FatVolume* volume, uint32_t cluster) {
    if (!clear_free_count(volume)) {
        return FAT_DEVICE_ERROR;
    }

    // Each cluster is freed as we go, so a damaged chain that loops back on
    // itself reaches a free cluster (0) and stops.
    while (is_cluster(volume, cluster)) {
        uint32_t next;

        if (!get_next(volume, cluster, &next) || !set_next(volume, cluster, 0)) {
            return FAT_DEVICE_ERROR;
        }

        cluster = next;
    }

    return FAT_OK;
}

static enum FatResult flush(struct FatVolume* volume) {
    return volume->device->flush(volume->device) ? FAT_OK : FAT_DEVICE_ERROR;
}

// ---- Folders ----

// Load the sector holding a folder entry and point to it. FAT_NOT_FOUND means
// the index is past the end of the folder.
static enum FatResult load_entry(struct FatVolume* volume, uint32_t folder, uint32_t index, uint8_t** data) {
    uint64_t sector = index / ENTRIES_PER_SECTOR;

    if (index >= MAX_FOLDER_ENTRIES) {
        return FAT_NOT_FOUND;
    }

    if (folder == 0 && !volume->is_fat32) {
        if (index >= volume->root_entries) {
            return FAT_NOT_FOUND;
        }
        sector += volume->root_start;
    } else {
        uint32_t cluster = folder == 0 ? volume->root_cluster : folder;

        for (uint64_t skip = sector / volume->sectors_per_cluster; skip > 0; skip--) {
            if (!is_cluster(volume, cluster)) {
                return FAT_DAMAGED;
            }
            if (!get_next(volume, cluster, &cluster)) {
                return FAT_DEVICE_ERROR;
            }
            if (cluster == END_OF_CHAIN) {
                return FAT_NOT_FOUND;
            }
        }

        if (!is_cluster(volume, cluster)) {
            return FAT_DAMAGED;
        }
        sector = cluster_sector(volume, cluster) + sector % volume->sectors_per_cluster;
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

// Save the sector loaded by load_entry.
static enum FatResult save_entry(struct FatVolume* volume) {
    if (!volume->device->write(volume->device, volume->folder_sector, volume->folder_cache)) {
        volume->folder_sector = NO_SECTOR;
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
static void read_short_name(const uint8_t* data, char* name) {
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
static void read_long_name_piece(const uint8_t* data, char* name) {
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

enum FatResult fat_next_entry(struct FatVolume* volume, uint32_t folder, uint32_t* index, struct FatEntry* entry) {
    // Long names are stored in pieces, last piece first, before the real entry.
    int pieces_left = -1;
    uint8_t checksum = 0;
    uint32_t first_index = 0;

    while (true) {
        uint8_t* data;
        enum FatResult result = load_entry(volume, folder, *index, &data);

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
                read_long_name_piece(data, entry->name);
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

        read_short_name(data, entry->short_name);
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
        entry->folder = folder;
        entry->first_index = first_index;
        entry->last_index = current;

        // a folder that points at cluster 0 would look like the root folder
        if (entry->is_folder && !is_cluster(volume, entry->cluster)) {
            return FAT_DAMAGED;
        }

        return FAT_OK;
    }
}

static enum FatResult find_in_folder(struct FatVolume* volume, uint32_t folder, const char* name, struct FatEntry* entry) {
    uint32_t index = 0;
    enum FatResult result;

    while ((result = fat_next_entry(volume, folder, &index, entry)) == FAT_OK) {
        if (same_name(entry->name, name) || same_name(entry->short_name, name)) {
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

enum FatResult fat_find(struct FatVolume* volume, const char* path, struct FatEntry* entry) {
    char part[FAT_NAME_SIZE];

    memset(entry, 0, sizeof(*entry));
    entry->is_folder = true; // the root folder

    while (next_part(&path, part)) {
        if (!entry->is_folder) {
            return FAT_NOT_A_FOLDER;
        }

        enum FatResult result = find_in_folder(volume, entry->cluster, part, entry);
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
    uint32_t folder;
    uint8_t short_name[11];
    const char* long_name; // NULL if the short one is enough
    uint32_t num_entries; // the pieces and the short name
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
static enum FatResult invent_short_name(struct FatVolume* volume, uint32_t folder, const char* name, uint8_t short_name[11]) {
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

        read_short_name(short_name, text);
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

static bool is_same_entry(const struct FatEntry* a, const struct FatEntry* b) {
    return a->folder == b->folder && a->last_index == b->last_index;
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
    new_name->folder = entry.cluster;
    if (!is_good_name(name)) {
        return FAT_BAD_NAME;
    }

    result = find_in_folder(volume, new_name->folder, name, &entry);
    if (result == FAT_OK && (renamed == NULL || !is_same_entry(&entry, renamed))) {
        return FAT_EXISTS;
    }
    if (result != FAT_OK && result != FAT_NOT_FOUND) {
        return result;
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
    struct NewName name;

    return prepare_create(volume, path, NULL, &name);
}

static bool clear_cluster(struct FatVolume* volume, uint32_t cluster) {
    static const uint8_t zeros[SECTOR_SIZE];

    for (uint32_t i = 0; i < volume->sectors_per_cluster; i++) {
        if (!write_data(volume, cluster_sector(volume, cluster) + i, zeros)) {
            return false;
        }
    }

    return true;
}

// Make a folder one cluster bigger.
static enum FatResult grow_folder(struct FatVolume* volume, uint32_t folder) {
    if (folder == 0 && !volume->is_fat32) {
        return FAT_FULL; // the FAT16 root folder has a fixed size
    }

    uint32_t last = folder == 0 ? volume->root_cluster : folder;
    for (uint32_t i = 0; i < MAX_FOLDER_ENTRIES; i++) {
        uint32_t next;

        if (!is_cluster(volume, last)) {
            return FAT_DAMAGED;
        }
        if (!get_next(volume, last, &next)) {
            return FAT_DEVICE_ERROR;
        }
        if (next == END_OF_CHAIN) {
            // clear the cluster before linking it, so old data is never seen
            // as folder entries
            uint32_t added;
            enum FatResult result = add_cluster(volume, 0, &added);

            if (result != FAT_OK) {
                return result;
            }
            if (!clear_cluster(volume, added) || !set_next(volume, last, added)) {
                free_chain(volume, added);
                return FAT_DEVICE_ERROR;
            }
            return FAT_OK;
        }
        last = next;
    }

    return FAT_DAMAGED;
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
static enum FatResult move_end(struct FatVolume* volume, uint32_t folder, uint32_t end, uint32_t new_end) {
    for (uint32_t index = end + 1; index <= new_end; index++) {
        uint8_t* data;
        enum FatResult result = load_entry(volume, folder, index, &data);

        if (result == FAT_NOT_FOUND) {
            return FAT_OK; // the folder is exactly full
        }
        if (result == FAT_OK && data[0] != ENTRY_END) {
            data[0] = ENTRY_END;
            result = save_entry(volume);
        }
        if (result != FAT_OK) {
            return result;
        }
    }

    return FAT_OK;
}

// Find free places next to each other. The folder grows if it has to.
static enum FatResult find_room(struct FatVolume* volume, uint32_t folder, uint32_t count, uint32_t* first) {
    uint32_t num_free = 0;
    uint32_t end = MAX_FOLDER_ENTRIES;

    for (uint32_t index = 0; index < MAX_FOLDER_ENTRIES; index++) {
        uint8_t* data;
        enum FatResult result = load_entry(volume, folder, index, &data);

        if (result == FAT_NOT_FOUND) {
            result = grow_folder(volume, folder);
            if (result == FAT_OK) {
                result = load_entry(volume, folder, index, &data);
            }
        }
        if (result != FAT_OK) {
            return result;
        }

        if (data[0] == ENTRY_END && end == MAX_FOLDER_ENTRIES) {
            end = index;
        }
        num_free = index >= end || data[0] == ENTRY_DELETED ? num_free + 1 : 0;
        if (num_free == count) {
            *first = index + 1 - count;
            return index >= end ? move_end(volume, folder, end, index + 1) : FAT_OK;
        }
    }

    return FAT_FULL;
}

// Add a name to its folder, with a date, or 0 for now. If added isn't NULL, it becomes the
// new entry.
static enum FatResult add_entry(struct FatVolume* volume, const struct NewName* name, uint8_t attributes, uint32_t cluster, uint32_t size, uint32_t changed, struct FatEntry* added) {
    uint32_t first;
    enum FatResult result = find_room(volume, name->folder, name->num_entries, &first);

    if (result != FAT_OK) {
        return result;
    }

    // The short name comes last. Until it is there, the pieces don't count.
    uint32_t last = first + name->num_entries - 1;
    for (uint32_t index = first; index <= last; index++) {
        uint8_t* data;

        result = load_entry(volume, name->folder, index, &data);
        if (result != FAT_OK) {
            volume->folder_sector = NO_SECTOR; // what wasn't saved doesn't count
            return result;
        }
        if (index < last) {
            fill_piece(data, name, last - index);
        } else {
            fill_entry(data, name->short_name, attributes, cluster, size);
            if (changed != 0) {
                set_changed(data, changed);
            }
        }

        // save a whole sector at once
        if (index == last || (index + 1) % ENTRIES_PER_SECTOR == 0) {
            result = save_entry(volume);
            if (result == FAT_OK && index < last) {
                result = flush(volume);
            }
            if (result != FAT_OK) {
                return result;
            }
        }
    }

    if (added != NULL) {
        memset(added, 0, sizeof(*added));
        read_short_name(name->short_name, added->short_name);
        if (name->long_name != NULL) {
            memcpy(added->name, name->long_name, strlen(name->long_name));
        } else {
            memcpy(added->name, added->short_name, sizeof(added->short_name));
        }
        added->is_folder = attributes & ATTRIBUTE_FOLDER;
        added->size = size;
        added->cluster = cluster;
        added->changed = changed;
        added->folder = name->folder;
        added->first_index = first;
        added->last_index = last;
    }
    return FAT_OK;
}

enum FatResult fat_make_folder(struct FatVolume* volume, const char* path) {
    struct NewName name;
    enum FatResult result = prepare_create(volume, path, NULL, &name);

    if (result != FAT_OK) {
        return result;
    }

    uint32_t cluster;
    result = add_cluster(volume, 0, &cluster);
    if (result != FAT_OK) {
        return result;
    }

    // every folder starts with "." (itself) and ".." (its parent)
    uint8_t data[SECTOR_SIZE] = { 0 };
    fill_entry(data, (const uint8_t*) ".          ", ATTRIBUTE_FOLDER, cluster, 0);
    fill_entry(data + ENTRY_SIZE, (const uint8_t*) "..         ", ATTRIBUTE_FOLDER, name.folder, 0);

    if (!clear_cluster(volume, cluster) || !write_data(volume, cluster_sector(volume, cluster), data)) {
        result = FAT_DEVICE_ERROR;
    } else {
        result = add_entry(volume, &name, ATTRIBUTE_FOLDER, cluster, 0, 0, NULL);
    }

    if (result != FAT_OK) {
        free_chain(volume, cluster);
        return result;
    }

    return flush(volume);
}

enum FatResult fat_remove(struct FatVolume* volume, const struct FatEntry* entry) {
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
    if (result == FAT_OK) {
        result = free_chain(volume, entry->cluster);
    }
    return result == FAT_OK ? flush(volume) : result;
}

enum FatResult fat_remove_name(struct FatVolume* volume, const struct FatEntry* entry) {
    // from the last to the first, so the pieces of a long name are never alone
    // with the wrong short name
    for (uint32_t i = entry->last_index + 1; i > entry->first_index; i--) {
        uint32_t index = i - 1;
        uint8_t* data;
        enum FatResult result = load_entry(volume, entry->folder, index, &data);

        if (result != FAT_OK) {
            volume->folder_sector = NO_SECTOR; // what wasn't saved doesn't count
            return result;
        }
        data[0] = ENTRY_DELETED;

        // save a whole sector at once
        if (index == entry->first_index || index % ENTRIES_PER_SECTOR == 0) {
            result = save_entry(volume);
            if (result != FAT_OK) {
                return result;
            }
        }
    }

    return flush(volume);
}

enum FatResult fat_set_read_only(struct FatVolume* volume, const struct FatEntry* entry, bool is_read_only) {
    uint8_t* data;
    enum FatResult result = load_entry(volume, entry->folder, entry->last_index, &data);

    if (result != FAT_OK) {
        return result;
    }

    if (is_read_only) {
        data[11] |= ATTRIBUTE_READ_ONLY;
    } else {
        data[11] &= ~ATTRIBUTE_READ_ONLY;
    }
    result = save_entry(volume);
    return result == FAT_OK ? flush(volume) : result;
}

enum FatResult fat_set_date(struct FatVolume* volume, const struct FatEntry* entry, uint32_t date) {
    uint8_t* data;

    if (entry->is_folder && entry->cluster == 0) {
        return FAT_OK; // the root folder has none
    }
    enum FatResult result = load_entry(volume, entry->folder, entry->last_index, &data);
    if (result == FAT_OK) {
        set_changed(data, date);
        result = save_entry(volume);
    }
    return result == FAT_OK ? flush(volume) : result;
}

// ---- Files ----

enum FatResult fat_rewrite_sector(struct FatVolume* volume, const struct FatEntry* entry, const uint8_t data[SECTOR_SIZE]) {
    if (entry->is_folder || entry->size != SECTOR_SIZE || !is_cluster(volume, entry->cluster)) {
        return FAT_DAMAGED;
    }
    return write_data(volume, cluster_sector(volume, entry->cluster), data) ? flush(volume) : FAT_DEVICE_ERROR;
}

void fat_open(struct FatVolume* volume, const struct FatEntry* entry, struct FatFile* file) {
    file->volume = volume;
    file->first_cluster = entry->cluster;
    file->cluster = entry->cluster;
    file->position = 0;
    file->size = entry->size;
}

enum FatResult fat_read(struct FatFile* file, uint8_t data[SECTOR_SIZE], uint32_t* length) {
    struct FatVolume* volume = file->volume;
    uint32_t left = file->size - file->position;

    *length = 0;
    if (left == 0) {
        return FAT_OK;
    }

    uint32_t offset = file->position % cluster_size(volume);
    if (file->position > 0 && offset == 0 && !get_next(volume, file->cluster, &file->cluster)) {
        return FAT_DEVICE_ERROR;
    }

    if (!is_cluster(volume, file->cluster)) {
        return FAT_DAMAGED;
    }

    if (!volume->device->read(volume->device, cluster_sector(volume, file->cluster) + offset / SECTOR_SIZE, data)) {
        return FAT_DEVICE_ERROR;
    }

    *length = left < SECTOR_SIZE ? left : SECTOR_SIZE;
    file->position += *length;
    return FAT_OK;
}

void fat_create(struct FatVolume* volume, struct FatFile* file) {
    memset(file, 0, sizeof(*file));
    file->volume = volume;
}

enum FatResult fat_write(struct FatFile* file, const uint8_t data[SECTOR_SIZE], uint32_t length) {
    struct FatVolume* volume = file->volume;
    uint32_t offset = file->size % cluster_size(volume);

    if (length == 0) {
        return FAT_OK;
    }

    if (length > UINT32_MAX - file->size) {
        return FAT_FULL; // FAT files stop at 4 GB
    }

    if (offset == 0) {
        enum FatResult result = add_cluster(volume, file->cluster, &file->cluster);
        if (result != FAT_OK) {
            return result;
        }
        if (file->first_cluster == 0) {
            file->first_cluster = file->cluster;
        }
    }

    // don't leave junk after the end of the file
    uint8_t padded[SECTOR_SIZE] = { 0 };
    if (length < SECTOR_SIZE) {
        memcpy(padded, data, length);
        data = padded;
    }

    if (!write_data(volume, cluster_sector(volume, file->cluster) + offset / SECTOR_SIZE, data)) {
        return FAT_DEVICE_ERROR;
    }

    file->size += length;
    return FAT_OK;
}

enum FatResult fat_finish(struct FatFile* file, const char* path) {
    struct NewName name;
    enum FatResult result = prepare_create(file->volume, path, NULL, &name);

    if (result == FAT_OK) {
        // the data must be on the disk before the name that points to it
        result = flush(file->volume);
    }
    if (result == FAT_OK) {
        result = add_entry(file->volume, &name, ATTRIBUTE_ARCHIVE, file->first_cluster, file->size, 0, NULL);
    }

    return result == FAT_OK ? flush(file->volume) : result;
}

void fat_cancel(struct FatFile* file) {
    free_chain(file->volume, file->first_cluster);
    flush(file->volume);
    file->first_cluster = 0;
}

enum FatResult fat_write_whole(struct FatVolume* volume, const char* path, const uint8_t* data, uint32_t size) {
    struct FatFile file;
    enum FatResult result = FAT_OK;

    fat_create(volume, &file);
    for (uint32_t done = 0; done < size && result == FAT_OK;) {
        uint8_t sector[SECTOR_SIZE];
        uint32_t length = size - done < SECTOR_SIZE ? size - done : SECTOR_SIZE;

        memcpy(sector, data + done, length);
        result = fat_write(&file, sector, length);
        done += length;
    }

    if (result == FAT_OK) {
        result = fat_finish(&file, path);
    }
    if (result != FAT_OK) {
        fat_cancel(&file);
    }

    return result;
}

// ---- Files that change in place ----

// Go to the cluster that has a sector. Missing clusters are added if asked.
static enum FatResult move_to(struct FatChain* chain, uint32_t sector, bool can_grow) {
    struct FatVolume* volume = chain->volume;
    uint32_t wanted = sector / volume->sectors_per_cluster;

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
    if (!is_cluster(volume, chain->cluster)) {
        return FAT_DAMAGED;
    }

    while (chain->number < wanted) {
        uint32_t next;

        if (!get_next(volume, chain->cluster, &next)) {
            return FAT_DEVICE_ERROR;
        }
        if (next == END_OF_CHAIN && can_grow) {
            enum FatResult result = add_cluster(volume, chain->cluster, &next);
            if (result != FAT_OK) {
                return result;
            }
        }
        if (!is_cluster(volume, next)) {
            return FAT_DAMAGED;
        }
        chain->cluster = next;
        chain->number++;
    }

    return FAT_OK;
}

static uint64_t chain_sector(struct FatChain* chain, uint32_t sector) {
    return cluster_sector(chain->volume, chain->cluster) + sector % chain->volume->sectors_per_cluster;
}

enum FatResult fat_chain_read(struct FatChain* chain, uint32_t sector, uint8_t data[SECTOR_SIZE]) {
    struct BlockDevice* device = chain->volume->device;
    enum FatResult result = move_to(chain, sector, false);

    if (result != FAT_OK) {
        return result;
    }
    return device->read(device, chain_sector(chain, sector), data) ? FAT_OK : FAT_DEVICE_ERROR;
}

enum FatResult fat_chain_read_many(struct FatChain* chain, uint32_t sector, uint32_t count, uint8_t* data) {
    struct BlockDevice* device = chain->volume->device;

    while (count > 0) {
        enum FatResult result = move_to(chain, sector, false);
        if (result != FAT_OK) {
            return result;
        }

        // take as many as are next to each other on the disk
        uint64_t start = chain_sector(chain, sector);
        uint32_t length = 1;
        while (device->read_many != NULL && length < count && length < BLOCK_MOST_SECTORS) {
            result = move_to(chain, sector + length, false);
            if (result != FAT_OK) {
                return result;
            }
            if (chain_sector(chain, sector + length) != start + length) {
                break;
            }
            length++;
        }

        if (!(length == 1 ? device->read(device, start, data) : device->read_many(device, start, length, data))) {
            return FAT_DEVICE_ERROR;
        }
        sector += length;
        count -= length;
        data += length * SECTOR_SIZE;
    }

    return FAT_OK;
}

enum FatResult fat_chain_write(struct FatChain* chain, uint32_t sector, const uint8_t data[SECTOR_SIZE]) {
    enum FatResult result = move_to(chain, sector, false);

    if (result != FAT_OK) {
        return result;
    }
    return write_data(chain->volume, chain_sector(chain, sector), data) ? FAT_OK : FAT_DEVICE_ERROR;
}

enum FatResult fat_chain_reserve(struct FatChain* chain, uint32_t sector) {
    return move_to(chain, sector, true);
}

enum FatResult fat_chain_cut(struct FatChain* chain, uint32_t num_sectors) {
    struct FatVolume* volume = chain->volume;
    uint32_t rest = chain->first_cluster;

    if (rest == 0) {
        return FAT_OK;
    }

    if (num_sectors == 0) {
        chain->first_cluster = 0;
        chain->cluster = 0;
    } else {
        enum FatResult result = move_to(chain, num_sectors - 1, false);
        if (result != FAT_OK) {
            return result;
        }
        if (!get_next(volume, chain->cluster, &rest)) {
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

static void set_place(uint8_t* data, uint32_t cluster, uint32_t size) {
    set16(data + 20, cluster >> 16);
    set16(data + 26, cluster & 0xFFFF);
    set32(data + 28, size);
}

enum FatResult fat_save_file(struct FatVolume* volume, struct FatEntry* entry, uint32_t cluster, uint32_t size) {
    uint8_t* data;
    enum FatResult result = flush(volume); // the data first, as in fat_finish

    if (result == FAT_OK) {
        result = load_entry(volume, entry->folder, entry->last_index, &data);
    }
    if (result == FAT_OK) {
        set_place(data, cluster, size);
        set_changed(data, entry->changed);
        data[11] |= ATTRIBUTE_ARCHIVE;
        result = save_entry(volume);
    }
    if (result != FAT_OK) {
        return result;
    }

    entry->cluster = cluster;
    entry->size = size;
    return flush(volume);
}

enum FatResult fat_rename(struct FatVolume* volume, struct FatEntry* entry, const char* path, const struct FatEntry* replaced) {
    struct FatEntry renamed;
    enum FatResult result;

    // If the power goes off in the middle, the file has both names. That is
    // better than none.
    if (replaced != NULL) {
        uint8_t* data;

        result = load_entry(volume, replaced->folder, replaced->last_index, &data);
        if (result == FAT_OK) {
            set_place(data, entry->cluster, entry->size);
            set_changed(data, entry->changed);
            result = save_entry(volume);
        }
        renamed = *replaced;
        renamed.cluster = entry->cluster;
        renamed.size = entry->size;
        renamed.changed = entry->changed;
    } else {
        struct NewName name;

        result = prepare_create(volume, path, entry, &name);
        if (result == FAT_OK && entry->is_folder && name.folder != entry->folder) {
            result = FAT_NOT_ALLOWED; // it also contains where its parent is
        }
        if (result == FAT_OK) {
            result = add_entry(volume, &name, entry->is_folder ? ATTRIBUTE_FOLDER : ATTRIBUTE_ARCHIVE, entry->cluster, entry->size, entry->changed, &renamed);
        }
    }
    if (result == FAT_OK) {
        result = flush(volume);
    }
    if (result == FAT_OK) {
        result = fat_remove_name(volume, entry);
        *entry = renamed;
    }

    return result;
}

// ---- Whole drives ----

bool fat_mount(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors) {
    uint8_t boot[SECTOR_SIZE];

    if (num_sectors == 0 || start >= device->num_sectors || !device->read(device, start, boot)) {
        return false;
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
    if (num_clusters < 4085 || num_clusters >= 0x0FFFFFF5) {
        return false;
    }

    memset(volume, 0, sizeof(*volume));
    volume->device = device;
    volume->is_fat32 = num_clusters >= 65525;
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
        if (root_entries != 0 || !is_cluster(volume, volume->root_cluster) || (get16(boot + 40) & 0x80)) {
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

bool fat_format(struct BlockDevice* device, uint64_t start, uint32_t num_sectors) {
    if (num_sectors < FAT_MIN_SECTORS || start + num_sectors > device->num_sectors) {
        return false;
    }

    // FAT16 up to 512 MB, then FAT32. FAT16 can't have more than 65524
    // clusters, so make them bigger until there are few enough.
    bool is_fat32 = num_sectors > 1024 * 1024;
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
    for (uint32_t sector = 0; sector < before_data + (is_fat32 ? sectors_per_cluster : 0); sector++) {
        if (!device->write(device, start + sector, data)) {
            return false;
        }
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
