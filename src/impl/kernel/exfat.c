#include "exfat.h"
#include "fat_parts.h"
#include "string.h"

// The boot sector
#define BOOT_SECTORS 11 // then comes their checksum
#define BOOT_COPY 12 // where all of that is once more
#define BOOT_FLAGS 106
#define FLAG_DIRTY 2
#define BOOT_PERCENT_USED 112
#define PERCENT_UNKNOWN 0xFF

// Entries in folders. The top bit says that it is used.
#define ENTRY_USED 0x80
#define ENTRY_BITMAP 0x81
#define ENTRY_CAPITALS 0x82
#define ENTRY_FILE 0x85
#define ENTRY_PLACE 0xC0
#define ENTRY_NAME 0xC1

#define HAS_PLACE 0x01
#define HAS_NO_CHAIN 0x02

#define LETTERS_PER_ENTRY 15
#define MOST_ENTRIES 19 // for one name
#define SET_SIZE (MOST_ENTRIES * ENTRY_SIZE)

// ---- Clusters ----

static bool load_bitmap(struct FatVolume* volume, uint32_t cluster) {
    uint64_t sector = volume->bitmap_start + (cluster - 2) / 8 / SECTOR_SIZE;

    if (volume->bitmap_sector == sector) {
        return true;
    }
    volume->bitmap_sector = NO_SECTOR;
    if (!volume->device->read(volume->device, sector, volume->bitmap_cache)) {
        return false;
    }
    volume->bitmap_sector = sector;
    return true;
}

static uint8_t* bitmap_byte(struct FatVolume* volume, uint32_t cluster) {
    return &volume->bitmap_cache[(cluster - 2) / 8 % SECTOR_SIZE];
}

bool exfat_is_used(struct FatVolume* volume, uint32_t cluster, bool* is_used) {
    if (!load_bitmap(volume, cluster)) {
        return false;
    }
    *is_used = *bitmap_byte(volume, cluster) & 1 << (cluster - 2) % 8;
    return true;
}

bool exfat_set_dirty(struct FatVolume* volume) {
    struct BlockDevice* device = volume->device;
    uint8_t boot[SECTOR_SIZE];

    volume->is_quiet = false;
    if (volume->is_dirty) {
        return true;
    }
    if (!device->read(device, volume->start, boot)) {
        return false;
    }
    boot[BOOT_FLAGS] |= FLAG_DIRTY;
    boot[BOOT_PERCENT_USED] = PERCENT_UNKNOWN; // how full it is, which we don't keep up to date

    // it must be there before anything else is
    volume->is_dirty = device->write(device, volume->start, boot) && device->flush(device);
    return volume->is_dirty;
}

bool exfat_set_clean(struct FatVolume* volume) {
    struct BlockDevice* device = volume->device;
    uint8_t boot[SECTOR_SIZE];

    // first everything else
    if (!device->flush(device) || !device->read(device, volume->start, boot)) {
        return false;
    }
    boot[BOOT_FLAGS] &= ~FLAG_DIRTY;
    if (!device->write(device, volume->start, boot)) {
        return false;
    }
    volume->is_dirty = false;
    return device->flush(device);
}

bool exfat_mark(struct FatVolume* volume, uint32_t first, uint32_t count, bool is_used) {
    if (!exfat_set_dirty(volume)) {
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        uint32_t cluster = first + i;

        if (!load_bitmap(volume, cluster)) {
            return false;
        }
        uint8_t bit = 1 << (cluster - 2) % 8;
        uint8_t* byte = bitmap_byte(volume, cluster);
        *byte = is_used ? *byte | bit : *byte & ~bit;

        // save a whole sector at once
        if ((i + 1 == count || (cluster - 1) % (8 * SECTOR_SIZE) == 0)
            && !volume->device->write(volume->device, volume->bitmap_sector, volume->bitmap_cache)) {
            volume->bitmap_sector = NO_SECTOR;
            volume->stays_dirty = true;
            return false;
        }
    }
    return true;
}

enum FatResult exfat_find_free(struct FatVolume* volume, uint32_t* found) {
    for (uint32_t i = 0; i < volume->num_clusters;) {
        uint32_t cluster = 2 + (volume->next_free - 2 + i) % volume->num_clusters;
        bool is_used;

        if (!exfat_is_used(volume, cluster, &is_used)) {
            return FAT_DEVICE_ERROR;
        }
        if (!is_used) {
            *found = cluster;
            return FAT_OK;
        }

        // skip 8 at once if they are all used
        bool is_whole = (cluster - 2) % 8 == 0 && volume->num_clusters + 2 - cluster >= 8;
        i += is_whole && *bitmap_byte(volume, cluster) == 0xFF ? 8 : 1;
    }

    return FAT_FULL;
}

// ---- Names ----

static uint16_t add_to_checksum(uint16_t sum, uint8_t byte) {
    return (uint16_t) (sum << 15 | sum >> 1) + byte;
}

static uint16_t set_checksum(const uint8_t* set, uint32_t count) {
    uint16_t sum = 0;

    for (uint32_t i = 0; i < count * ENTRY_SIZE; i++) {
        if (i != 2 && i != 3) { // that is where it goes
            sum = add_to_checksum(sum, set[i]);
        }
    }
    return sum;
}

// So that others can find a name faster. New names only have English letters.
static uint16_t name_checksum(const char* name) {
    uint16_t sum = 0;

    for (; *name != '\0'; name++) {
        sum = add_to_checksum(add_to_checksum(sum, to_upper(*name)), 0);
    }
    return sum;
}

static uint32_t count_name_entries(uint32_t length) {
    return (length + LETTERS_PER_ENTRY - 1) / LETTERS_PER_ENTRY;
}

bool exfat_is_free_entry(uint8_t type) {
    return !(type & ENTRY_USED);
}

uint32_t exfat_count_entries(const char* name) {
    return 2 + count_name_entries(strlen(name));
}

static enum FatResult read_set(struct FatVolume* volume, FatPlace folder, uint32_t first, uint32_t count, uint8_t* set) {
    for (uint32_t i = 0; i < count; i++) {
        uint8_t* data;
        enum FatResult result = fat_load_entry(volume, folder, first + i, &data);

        if (result != FAT_OK) {
            return result == FAT_NOT_FOUND ? FAT_DAMAGED : result;
        }
        memcpy(set + i * ENTRY_SIZE, data, ENTRY_SIZE);
    }
    return FAT_OK;
}

// From the last to the first, so that a new name doesn't count until it is complete.
static enum FatResult write_set(struct FatVolume* volume, FatPlace folder, uint32_t first, uint32_t count, const uint8_t* set) {
    for (uint32_t i = count; i-- > 0;) {
        uint8_t* data;
        enum FatResult result = fat_load_entry(volume, folder, first + i, &data);

        if (result == FAT_OK) {
            memcpy(data, set + i * ENTRY_SIZE, ENTRY_SIZE);

            // save a whole sector at once
            if (i == 0 || (first + i) % ENTRIES_PER_SECTOR == 0) {
                result = fat_save_entry(volume);
                if (result == FAT_OK && i > 0 && !volume->device->flush(volume->device)) {
                    result = FAT_DEVICE_ERROR;
                }
            }
        }
        if (result != FAT_OK) {
            volume->folder_sector = NO_SECTOR; // what wasn't saved doesn't count
            return result;
        }
    }
    return FAT_OK;
}

static bool is_good_set(const uint8_t* set, uint32_t count) {
    uint32_t length = set[ENTRY_SIZE + 3];
    uint32_t num_names = count_name_entries(length);

    if (set[ENTRY_SIZE] != ENTRY_PLACE || length == 0 || num_names > count - 2) {
        return false;
    }
    for (uint32_t i = 0; i < num_names; i++) {
        if (set[(2 + i) * ENTRY_SIZE] != ENTRY_NAME) {
            return false;
        }
    }
    return true;
}

static void read_entry(const struct FatVolume* volume, const uint8_t* set, struct FatEntry* entry) {
    const uint8_t* place = set + ENTRY_SIZE;
    uint32_t length = place[3];
    uint32_t first = get32(place + 20);
    uint64_t size = get64(place + 24);
    uint64_t written = get64(place + 8);
    uint64_t cluster_size = (uint64_t) volume->sectors_per_cluster * SECTOR_SIZE;

    for (uint32_t i = 0; i < length; i++) {
        const uint8_t* letters = set + (2 + i / LETTERS_PER_ENTRY) * ENTRY_SIZE + 2;
        uint16_t letter = get16(letters + i % LETTERS_PER_ENTRY * 2);

        entry->name[i] = letter >= ' ' && letter < 127 ? (char) letter : '?';
    }
    entry->name[length] = '\0';
    entry->short_name[0] = '\0';

    entry->is_folder = set[4] & ATTRIBUTE_FOLDER;
    entry->is_read_only = set[4] & ATTRIBUTE_READ_ONLY;
    entry->size = entry->is_folder ? 0 : size;
    entry->written = written < size && !entry->is_folder ? written : size;
    entry->changed = get32(set + 12);
    entry->cluster = size == 0 ? 0 : first;
    if (size > 0 && (place[1] & HAS_NO_CHAIN)) {
        uint64_t count = (size - 1) / cluster_size + 1;

        // too many is a mistake, which shows as soon as someone uses it
        entry->cluster = make_run(first, count < UINT32_MAX ? count : UINT32_MAX);
    }
}

enum FatResult exfat_next_entry(struct FatVolume* volume, FatPlace folder, uint32_t* index, struct FatEntry* entry) {
    while (true) {
        uint8_t set[SET_SIZE];
        uint8_t* data;
        enum FatResult result = fat_load_entry(volume, folder, *index, &data);

        if (result != FAT_OK) {
            return result;
        }
        if (data[0] == ENTRY_END) {
            return FAT_NOT_FOUND;
        }

        uint32_t first = (*index)++;
        uint32_t count = data[1] + 1;
        if (data[0] != ENTRY_FILE || count < 3 || count > MOST_ENTRIES) {
            continue;
        }
        result = read_set(volume, folder, first, count, set);
        if (result == FAT_DEVICE_ERROR) {
            return result;
        }
        if (result != FAT_OK || !is_good_set(set, count)) {
            continue;
        }

        *index = first + count;
        read_entry(volume, set, entry);
        entry->folder = folder;
        entry->first_index = first;
        entry->last_index = first + count - 1;

        // a folder that points at cluster 0 would look like the root folder
        return entry->is_folder && !fat_is_cluster(volume, entry->cluster) ? FAT_DAMAGED : FAT_OK;
    }
}

static void fill_set(uint8_t* set, uint32_t count, const struct FatEntry* entry, int changes) {
    uint8_t* place = set + ENTRY_SIZE;
    uint64_t size = entry->is_folder ? entry->written : entry->size;

    set[4] |= entry->is_folder ? ATTRIBUTE_FOLDER : ATTRIBUTE_ARCHIVE;
    if (changes & CHANGE_READ_ONLY) {
        set[4] = entry->is_read_only ? set[4] | ATTRIBUTE_READ_ONLY : set[4] & ~ATTRIBUTE_READ_ONLY;
    }
    if (changes & CHANGE_DATE) {
        set32(set + 12, entry->changed);
        set[21] = 0; // smaller parts of a second
        set[23] = 0; // the time zone: unknown
    }
    if (changes & CHANGE_PLACE) {
        place[1] = HAS_PLACE | (run_of(entry->cluster) > 0 ? HAS_NO_CHAIN : 0);
        set64(place + 8, entry->written < size ? entry->written : size);
        set32(place + 20, first_of(entry->cluster));
        set64(place + 24, size);
    }
    set16(set + 2, set_checksum(set, count));
}

enum FatResult exfat_add_entry(struct FatVolume* volume, const struct FatEntry* entry) {
    uint8_t set[SET_SIZE] = { 0 };
    uint32_t count = entry->last_index - entry->first_index + 1;
    uint32_t length = strlen(entry->name);

    set[0] = ENTRY_FILE;
    set[1] = count - 1;
    set32(set + 8, fat_date_now()); // created
    set32(set + 16, fat_date_now()); // last opened, which isn't kept up to date
    set[ENTRY_SIZE] = ENTRY_PLACE;
    set[ENTRY_SIZE + 3] = length;
    set16(set + ENTRY_SIZE + 4, name_checksum(entry->name));
    for (uint32_t i = 0; i < length; i++) {
        uint8_t* data = set + (2 + i / LETTERS_PER_ENTRY) * ENTRY_SIZE;

        data[0] = ENTRY_NAME;
        set16(data + 2 + i % LETTERS_PER_ENTRY * 2, entry->name[i]);
    }

    fill_set(set, count, entry, CHANGE_ALL);
    return write_set(volume, entry->folder, entry->first_index, count, set);
}

static enum FatResult read_old(struct FatVolume* volume, const struct FatEntry* entry, uint8_t* set, uint32_t* count) {
    *count = entry->last_index - entry->first_index + 1;
    if (*count < 3 || *count > MOST_ENTRIES) {
        return FAT_DAMAGED;
    }

    enum FatResult result = read_set(volume, entry->folder, entry->first_index, *count, set);
    if (result == FAT_OK && (set[0] != ENTRY_FILE || set[1] != *count - 1 || !is_good_set(set, *count))) {
        result = FAT_DAMAGED;
    }
    return result;
}

enum FatResult exfat_update_entry(struct FatVolume* volume, const struct FatEntry* entry, int changes) {
    uint8_t set[SET_SIZE];
    uint32_t count;
    enum FatResult result = read_old(volume, entry, set, &count);

    if (result != FAT_OK) {
        return result;
    }
    fill_set(set, count, entry, changes);
    return write_set(volume, entry->folder, entry->first_index, count, set);
}

enum FatResult exfat_remove_entry(struct FatVolume* volume, const struct FatEntry* entry) {
    uint8_t set[SET_SIZE];
    uint32_t count;
    enum FatResult result = read_old(volume, entry, set, &count);

    for (uint32_t i = 0; i < count && result == FAT_OK; i++) {
        uint8_t* data;

        result = fat_load_entry(volume, entry->folder, entry->first_index + i, &data);
        if (result == FAT_OK) {
            data[0] &= ~ENTRY_USED;
            if (i + 1 == count || (entry->first_index + i + 1) % ENTRIES_PER_SECTOR == 0) {
                result = fat_save_entry(volume);
            }
        }
    }
    if (result != FAT_OK) {
        volume->folder_sector = NO_SECTOR;
    }
    return result;
}

// ---- Whole drives ----

static bool get_checksum(struct BlockDevice* device, uint64_t start, uint32_t* result) {
    uint8_t data[SECTOR_SIZE];
    uint32_t sum = 0;

    for (int sector = 0; sector < BOOT_SECTORS; sector++) {
        if (!device->read(device, start + sector, data)) {
            return false;
        }
        for (int i = 0; i < SECTOR_SIZE; i++) {
            if (sector > 0 || (i != BOOT_FLAGS && i != BOOT_FLAGS + 1 && i != BOOT_PERCENT_USED)) {
                sum = (sum << 31 | sum >> 1) + data[i];
            }
        }
    }
    *result = sum;
    return true;
}

static bool is_checksum_right(struct BlockDevice* device, uint64_t start) {
    uint8_t data[SECTOR_SIZE];
    uint32_t sum;

    return get_checksum(device, start, &sum) && device->read(device, start + BOOT_SECTORS, data) && get32(data) == sum;
}

static bool find_bitmap(struct FatVolume* volume) {
    uint64_t cluster_size = (uint64_t) volume->sectors_per_cluster * SECTOR_SIZE;
    uint8_t* data;

    for (uint32_t index = 0; fat_load_entry(volume, 0, index, &data) == FAT_OK && data[0] != ENTRY_END; index++) {
        if (data[0] != ENTRY_BITMAP || (data[1] & 1)) {
            continue;
        }

        uint32_t first = get32(data + 20);
        uint64_t size = (volume->num_clusters + 7) / 8;
        FatPlace place = first;
        if (get64(data + 24) < size) {
            return false;
        }

        // every system keeps it in one piece, so we count on that
        for (uint32_t i = 0; i < (size + cluster_size - 1) / cluster_size; i++) {
            if (!fat_is_cluster(volume, place) || place != first + i || !fat_get_next(volume, place, &place)) {
                return false;
            }
        }
        volume->bitmap_start = fat_cluster_sector(volume, first);
        return true;
    }
    return false;
}

bool exfat_mount(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors) {
    uint8_t boot[SECTOR_SIZE];

    if (start + BOOT_SECTORS >= device->num_sectors || !device->read(device, start, boot)
        || boot[510] != 0x55 || boot[511] != 0xAA || !is_checksum_right(device, start)) {
        return false;
    }

    uint64_t total = get64(boot + 72);
    uint32_t fat_start = get32(boot + 80);
    uint32_t fat_size = get32(boot + 84);
    uint32_t data_start = get32(boot + 88);
    uint32_t num_clusters = get32(boot + 92);
    uint8_t sector_shift = boot[108];
    uint8_t cluster_shift = boot[109];

    // two tables are only on a kind of exFAT for old phones
    if (sector_shift != 9 || cluster_shift > 16 || boot[110] != 1) {
        return false;
    }
    if (total > num_sectors || total > device->num_sectors - start || num_clusters == 0 || num_clusters >= MOST_CLUSTERS) {
        return false;
    }
    if (fat_start <= BOOT_SECTORS || (uint64_t) fat_start + fat_size > data_start
        || (uint64_t) fat_size * SECTOR_SIZE < ((uint64_t) num_clusters + 2) * 4
        || data_start + ((uint64_t) num_clusters << cluster_shift) > total) {
        return false;
    }

    memset(volume, 0, sizeof(*volume));
    volume->device = device;
    volume->is_exfat = true;
    volume->stays_dirty = boot[BOOT_FLAGS] & FLAG_DIRTY;
    volume->start = start;
    volume->sectors_per_cluster = 1u << cluster_shift;
    volume->num_clusters = num_clusters;
    volume->num_fats = 1;
    volume->sectors_per_fat = fat_size;
    volume->fat_start = start + fat_start;
    volume->root_cluster = get32(boot + 96);
    volume->data_start = start + data_start;
    volume->next_free = 2;
    volume->fat_sector = NO_SECTOR;
    volume->folder_sector = NO_SECTOR;
    volume->bitmap_sector = NO_SECTOR;
    return fat_is_cluster(volume, volume->root_cluster) && find_bitmap(volume);
}

// Which capital belongs to each letter: itself, except for a to z. 0xFFFF means that so many
// letters are their own capital. Returns the size.
static uint32_t make_capitals(uint8_t data[SECTOR_SIZE]) {
    uint32_t size = 0;

    memset(data, 0, SECTOR_SIZE);
    set16(data, 0xFFFF);
    set16(data + 2, 'a');
    for (size = 4; size < 4 + 26 * 2; size += 2) {
        set16(data + size, 'A' + (size - 4) / 2);
    }
    set16(data + size, 0xFFFF);
    set16(data + size + 2, 0x10000 - ('z' + 1));
    return size + 4;
}

// Put these clusters in the table, one after the other.
static bool write_chain(struct BlockDevice* device, uint64_t table, uint32_t first, uint32_t count) {
    uint8_t data[SECTOR_SIZE];
    uint32_t cluster = first;

    while (cluster < first + count) {
        uint64_t sector = table + cluster / (SECTOR_SIZE / 4);

        if (!device->read(device, sector, data)) {
            return false;
        }
        do {
            set32(data + cluster % (SECTOR_SIZE / 4) * 4, cluster + 1 < first + count ? cluster + 1 : 0xFFFFFFFF);
            cluster++;
        } while (cluster < first + count && cluster % (SECTOR_SIZE / 4) != 0);
        if (!device->write(device, sector, data)) {
            return false;
        }
    }
    return true;
}

static bool write_boot(struct BlockDevice* device, uint64_t start, const uint8_t boot[SECTOR_SIZE]) {
    uint8_t data[SECTOR_SIZE] = { 0 };
    uint32_t sum;

    set16(data + 510, 0xAA55);
    for (int sector = 1; sector <= 8; sector++) {
        if (!device->write(device, start + sector, data)) {
            return false;
        }
    }

    // The sum needs the first sector, so that one is there shortly before it is valid.
    if (!device->write(device, start, boot) || !get_checksum(device, start, &sum)) {
        return false;
    }
    for (int i = 0; i < SECTOR_SIZE; i += 4) {
        set32(data + i, sum);
    }
    return device->write(device, start + BOOT_SECTORS, data);
}

bool exfat_format(struct BlockDevice* device, uint64_t start, uint64_t num_sectors, uint32_t serial) {
    if (num_sectors < FAT_MIN_SECTORS || start > device->num_sectors || num_sectors > device->num_sectors - start) {
        return false;
    }

    // the same sizes as Windows: 4 KB up to 256 MB, 32 KB up to 32 GB, and then 128 KB
    int shift = num_sectors <= 512 * 1024 ? 3 : num_sectors <= 64 * 1024 * 1024 ? 6 : 8;
    while (num_sectors >> shift > 64 * 1024 * 1024) {
        shift++;
    }

    uint32_t cluster_size = SECTOR_SIZE << shift;
    uint32_t unit = num_sectors <= 128 * 1024 ? 64 : 2048; // flash drives like round places
    uint64_t table_size = ((num_sectors >> shift) + 2) * 4 / SECTOR_SIZE + 1;
    uint64_t data_start = (unit + table_size + unit - 1) / unit * unit;
    uint32_t num_clusters = (num_sectors - data_start) >> shift;
    uint32_t bitmap_size = (num_clusters + 7) / 8;
    uint32_t bitmap_clusters = (bitmap_size + cluster_size - 1) / cluster_size;
    uint32_t capitals = 2 + bitmap_clusters;
    uint32_t root = capitals + 1;
    uint32_t num_used = bitmap_clusters + 2;
    uint64_t table = start + unit;
    uint64_t heap = start + data_start;
    uint8_t data[SECTOR_SIZE] = { 0 };

    // the boot sector is cleared first and written last, so a half-done format can't be used
    if (!fat_clear(device, start, data_start) || !fat_clear(device, heap, (uint64_t) num_used << shift)) {
        return false;
    }

    set32(data, 0xFFFFFFF8);
    set32(data + 4, 0xFFFFFFFF);
    if (!device->write(device, table, data) || !write_chain(device, table, 2, bitmap_clusters)
        || !write_chain(device, table, capitals, 1) || !write_chain(device, table, root, 1)) {
        return false;
    }

    for (uint32_t i = 0; i < num_used; i += SECTOR_SIZE * 8) {
        memset(data, 0, SECTOR_SIZE);
        for (uint32_t bit = 0; bit < SECTOR_SIZE * 8 && i + bit < num_used; bit++) {
            data[bit / 8] |= 1 << bit % 8;
        }
        if (!device->write(device, heap + i / 8 / SECTOR_SIZE, data)) {
            return false;
        }
    }

    uint32_t capitals_size = make_capitals(data);
    uint32_t capitals_sum = 0;
    for (uint32_t i = 0; i < capitals_size; i++) {
        capitals_sum = (capitals_sum << 31 | capitals_sum >> 1) + data[i];
    }
    if (!device->write(device, heap + ((uint64_t) (capitals - 2) << shift), data)) {
        return false;
    }

    memset(data, 0, SECTOR_SIZE);
    data[0] = ENTRY_BITMAP;
    set32(data + 20, 2);
    set64(data + 24, bitmap_size);
    data[ENTRY_SIZE] = ENTRY_CAPITALS;
    set32(data + ENTRY_SIZE + 4, capitals_sum);
    set32(data + ENTRY_SIZE + 20, capitals);
    set64(data + ENTRY_SIZE + 24, capitals_size);
    if (!device->write(device, heap + ((uint64_t) (root - 2) << shift), data)) {
        return false;
    }

    memset(data, 0, SECTOR_SIZE);
    memcpy(data, "\xEB\x76\x90" "EXFAT   ", 11);
    set64(data + 64, start);
    set64(data + 72, num_sectors);
    set32(data + 80, unit);
    set32(data + 84, table_size);
    set32(data + 88, data_start);
    set32(data + 92, num_clusters);
    set32(data + 96, root);
    set32(data + 100, serial);
    set16(data + 104, 0x0100); // the version of exFAT
    data[108] = 9; // sectors of 512 bytes
    data[109] = shift;
    data[110] = 1; // one table
    data[111] = 0x80; // hard disk
    data[BOOT_PERCENT_USED] = PERCENT_UNKNOWN;
    set16(data + 510, 0xAA55);
    return write_boot(device, start + BOOT_COPY, data) && device->flush(device) && write_boot(device, start, data) && device->flush(device);
}
