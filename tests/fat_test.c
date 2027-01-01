// Tests for the FAT file system. Runs on the build machine: make test
// Give it a folder to also save the finished disk images there.
#include "fat.h"
#include "string.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

static void remount();
static uint32_t lost_clusters;
static bool is_checking_names = true;
static void check_disk();
static enum FatResult make_file(const char* path, uint32_t size, uint32_t seed);
static void check_file(const char* path, uint32_t size, uint32_t seed);

static uint8_t* disk;
static int writes_left = -1; // fail once this reaches 0; -1 never fails

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    if (sector >= device->num_sectors) return false;
    memcpy(data, disk + sector * SECTOR_SIZE, SECTOR_SIZE);
    return true;
}

static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    CHECK(sector < device->num_sectors);
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    memcpy(disk + sector * SECTOR_SIZE, data, SECTOR_SIZE);
    return true;
}

static uint32_t most_at_once = 0;

static bool disk_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    CHECK(count > 1 && count <= BLOCK_MOST_SECTORS);
    if (count > most_at_once) most_at_once = count;
    if (sector >= device->num_sectors || count > device->num_sectors - sector) return false;
    memcpy(data, disk + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return true;
}

static bool disk_flush(struct BlockDevice* device) {
    (void) device;
    return true;
}

static struct BlockDevice device = { .read = disk_read, .write = disk_write, .flush = disk_flush };
static struct FatVolume volume;
static uint64_t volume_start;

static void put(uint8_t* data, uint32_t value, int size) {
    for (int i = 0; i < size; i++) data[i] = value >> (8 * i);
}

static uint32_t get(const uint8_t* data, int size) {
    uint32_t value = 0;
    for (int i = 0; i < size; i++) value |= (uint32_t) data[i] << (8 * i);
    return value;
}

static void new_disk(uint32_t sectors) {
    free(disk);
    disk = calloc(sectors, SECTOR_SIZE);
    device.num_sectors = sectors;
}

// A 35 MB FAT32 disk that starts at sector 63, like a partition.
#define FAT32_START 63
static void new_fat32() {
    uint32_t total = 70000, fat_size = 560;
    new_disk(FAT32_START + total);
    uint8_t* boot = disk + FAT32_START * SECTOR_SIZE;
    memcpy(boot, "\xEB\x58\x90MSWIN4.1", 11);
    put(boot + 11, 512, 2); boot[13] = 1; put(boot + 14, 32, 2); boot[16] = 2; boot[21] = 0xF8;
    put(boot + 32, total, 4); put(boot + 36, fat_size, 4); put(boot + 44, 2, 4); put(boot + 48, 1, 2);
    boot[66] = 0x29; memcpy(boot + 71, "TEST       FAT32   ", 19);
    put(boot + 510, 0xAA55, 2);
    put(boot + 512, 0x41615252, 4); put(boot + 512 + 484, 0x61417272, 4);
    put(boot + 512 + 488, 1234, 4); put(boot + 512 + 510, 0xAA55, 2);
    for (int i = 0; i < 2; i++) {
        uint8_t* fat = boot + (32 + i * fat_size) * 512;
        put(fat, 0x0FFFFFF8, 4); put(fat + 4, 0x0FFFFFFF, 4); put(fat + 8, 0x0FFFFFFF, 4);
    }
    volume_start = FAT32_START;
    CHECK(fat_mount(&volume, &device, FAT32_START, total));
    CHECK(volume.is_fat32);
}

static void new_fat16() {
    new_disk(16384);
    volume_start = 0;
    CHECK(fat_format(&device, 0, 16384));
    CHECK(fat_mount(&volume, &device, 0, 16384));
    CHECK(!volume.is_fat32);
}

// FAT16 with four sectors in each cluster.
static void new_fat16_large_clusters() {
    new_disk(40000);
    volume_start = 0;
    CHECK(fat_format(&device, 0, 40000));
    disk[13] = 4;
    CHECK(fat_mount(&volume, &device, 0, 40000));
    CHECK(!volume.is_fat32 && volume.sectors_per_cluster == 4);
}

// The way the installer does it: a partition at 1 MB, FAT32 because it is big.
static void new_fat32_formatted() {
    new_disk(1300000);
    memset(disk + 2048 * 512, 0xEE, 4000 * 512); // old junk
    volume_start = 2048;
    CHECK(fat_format(&device, 2048, 1300000 - 2048));
    remount();
    CHECK(volume.is_fat32 && volume.sectors_per_cluster == 8);
    CHECK(memcmp(disk + 2048 * 512, disk + (2048 + 6) * 512, 512) == 0);
}

static void test_format_sizes() {
    uint32_t sizes[] = { 8192, 20000, 65535, 65536, 262144, 1048576, 1048577, 3000000 };
    for (int i = 0; i < 8; i++) {
        new_disk(sizes[i] + 2048);
        CHECK(fat_format(&device, 2048, sizes[i]));
        CHECK(fat_mount(&volume, &device, 2048, sizes[i]));
        CHECK(volume.is_fat32 == (sizes[i] > 1048576));
        CHECK(make_file("/a.txt", 100000, 1) == FAT_OK);
        check_file("/a.txt", 100000, 1);
        check_disk();
        CHECK(lost_clusters == 0);
        for (int j = 0; j < 2048 * 512; j++) CHECK(disk[j] == 0); // stayed in its partition
    }
    CHECK(!fat_format(&device, 2048, 8191));
    CHECK(!fat_format(&device, 4096, 3000000));
}

// Forget everything held in memory, as if after a restart.
static void remount() {
    CHECK(fat_mount(&volume, &device, volume_start, device.num_sectors - volume_start));
}

// ---- Independent checker: every used cluster belongs to exactly one item ----

static uint8_t* used;

static uint32_t raw_next(uint32_t cluster) {
    int size = volume.is_fat32 ? 4 : 2;
    uint32_t value = get(disk + volume.fat_start * 512 + cluster * size, size);
    if (volume.is_fat32) value &= 0x0FFFFFFF;
    return value;
}

static uint32_t claim_chain(uint32_t cluster) {
    uint32_t count = 0;
    while (cluster < (volume.is_fat32 ? 0x0FFFFFF8u : 0xFFF8u)) {
        CHECK(cluster >= 2 && cluster < volume.num_clusters + 2);
        CHECK(!used[cluster]);
        used[cluster] = 1;
        count++;
        cluster = raw_next(cluster);
    }
    return count;
}

// Read a folder without the code that is tested: every long name must be complete,
// in the right order and belong to its short name, and no short name is there twice.
static void check_names(uint32_t folder) {
    static uint8_t raw[65536 * 32];
    static const int offsets[] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    uint32_t size = 0, cluster = folder ? folder : volume.root_cluster, bytes = volume.sectors_per_cluster * 512;
    if (folder == 0 && !volume.is_fat32) {
        size = volume.root_entries * 32;
        memcpy(raw, disk + volume.root_start * 512, size);
    } else for (; cluster < (volume.is_fat32 ? 0x0FFFFFF8u : 0xFFF8u); cluster = raw_next(cluster), size += bytes) {
        memcpy(raw + size, disk + (volume.data_start + (cluster - 2) * volume.sectors_per_cluster) * 512, bytes);
    }
    struct FatEntry entry;
    uint32_t next_index = 0;
    for (uint32_t i = 0; i < size / 32 && raw[i * 32] != 0; i++) {
        uint8_t* data = raw + i * 32;
        char name[300] = "";
        int pieces = 0;
        if (data[0] == 0xE5 || data[0] == '.') continue;
        if (data[11] == 0x0F) {
            CHECK(data[0] & 0x40);
            pieces = data[0] & 0x1F;
            CHECK(pieces >= 1 && pieces <= 20);
            uint8_t sum = 0;
            for (int j = 0; j < 11; j++) sum = (uint8_t) ((sum << 7) | (sum >> 1)) + data[pieces * 32 + j];
            bool is_over = false;
            for (int piece = 1; piece <= pieces; piece++) {
                uint8_t* at = data + (pieces - piece) * 32;
                CHECK((at[0] & 0xBF) == piece && at[11] == 0x0F && at[12] == 0 && at[13] == sum && get(at + 26, 2) == 0);
                for (int j = 0; j < 13; j++) {
                    uint32_t letter = get(at + offsets[j], 2);
                    if (is_over) CHECK(letter == 0xFFFF);
                    else if (letter == 0) { is_over = true; CHECK(j > 0); }
                    else { CHECK(letter >= 32 && letter < 127); name[(piece - 1) * 13 + j] = letter; }
                }
            }
            i += pieces;
            data += pieces * 32;
        }
        CHECK(i < size / 32 && data[0] != 0 && data[0] != 0xE5 && data[11] != 0x0F);
        for (uint32_t j = 0; j < i; j++) if (raw[j * 32] != 0xE5 && raw[j * 32 + 11] != 0x0F) CHECK(memcmp(raw + j * 32, data, 11) != 0);
        CHECK(fat_next_entry(&volume, folder, &next_index, &entry) == FAT_OK && entry.last_index == i);
        if (pieces > 0) CHECK(strcmp(entry.name, name) == 0);
    }
}

static void check_folder(uint32_t folder) {
    struct FatEntry entry;
    uint32_t index = 0;
    enum FatResult result;
    while ((result = fat_next_entry(&volume, folder, &index, &entry)) == FAT_OK) {
        uint32_t clusters = entry.cluster ? claim_chain(entry.cluster) : 0;
        if (entry.is_folder) {
            uint8_t* data = disk + (volume.data_start + (entry.cluster - 2) * volume.sectors_per_cluster) * 512;
            CHECK(memcmp(data, ".          ", 11) == 0 && memcmp(data + 32, "..         ", 11) == 0);
            CHECK((get(data + 26, 2) | get(data + 20, 2) << 16) == entry.cluster);
            CHECK((get(data + 58, 2) | get(data + 52, 2) << 16) == folder);
            if (is_checking_names) check_names(entry.cluster);
            check_folder(entry.cluster);
        } else {
            uint32_t size = volume.sectors_per_cluster * 512;
            CHECK(clusters == (entry.size + size - 1) / size);
        }
    }
    CHECK(result == FAT_NOT_FOUND);
}

static void check_disk() {
    used = calloc(volume.num_clusters + 2, 1);
    lost_clusters = 0;
    if (is_checking_names) check_names(0);
    CHECK(memcmp(disk + volume.fat_start * 512, disk + (volume.fat_start + volume.sectors_per_fat) * 512, volume.sectors_per_fat * 512) == 0);
    if (volume.is_fat32) claim_chain(volume.root_cluster);
    check_folder(0);
    for (uint32_t i = 2; i < volume.num_clusters + 2; i++) {
        lost_clusters += raw_next(i) != 0 && !used[i];
    }
    free(used);
}

// ---- Helpers ----

static uint8_t pattern(uint32_t seed, uint32_t i) {
    return (seed * 31 + i * 7 + i / 512) & 0xFF;
}

static enum FatResult make_file(const char* path, uint32_t size, uint32_t seed) {
    struct FatFile file;
    enum FatResult result = FAT_OK;
    fat_create(&volume, &file);
    for (uint32_t done = 0; done < size && result == FAT_OK; done += 512) {
        uint8_t data[512];
        for (uint32_t i = 0; i < 512; i++) data[i] = pattern(seed, done + i);
        result = fat_write(&file, data, size - done < 512 ? size - done : 512);
    }
    if (result == FAT_OK) result = fat_finish(&file, path);
    if (result != FAT_OK) fat_cancel(&file);
    return result;
}

static void check_file(const char* path, uint32_t size, uint32_t seed) {
    struct FatEntry entry;
    struct FatFile file;
    uint32_t done = 0, length;
    uint8_t data[512];
    CHECK(fat_find(&volume, path, &entry) == FAT_OK);
    CHECK(!entry.is_folder && entry.size == size);
    fat_open(&volume, &entry, &file);
    while (true) {
        CHECK(fat_read(&file, data, &length) == FAT_OK);
        if (length == 0) break;
        for (uint32_t i = 0; i < length; i++) CHECK(data[i] == pattern(seed, done + i));
        done += length;
    }
    CHECK(done == size);

    // and the same with many sectors at once, starting anywhere
    uint32_t num_sectors = (size + 511) / 512;
    if (size == 0) return;
    uint8_t* whole = malloc(num_sectors * 512);
    for (int turn = 0; turn < 3; turn++) {
        struct FatChain chain = { .volume = &volume, .first_cluster = entry.cluster };
        device.read_many = turn == 2 ? NULL : disk_read_many;
        for (uint32_t i = 0; i < num_sectors;) {
            uint32_t count = turn == 0 ? num_sectors : 1 + rand() % (num_sectors - i);
            CHECK(fat_chain_read_many(&chain, i, count, whole + i * 512) == FAT_OK);
            i += count;
        }
        for (uint32_t i = 0; i < size; i++) CHECK(whole[i] == pattern(seed, i));
    }
    device.read_many = disk_read_many;
    free(whole);
}

static enum FatResult remove_path(const char* path) {
    struct FatEntry entry;
    enum FatResult result = fat_find(&volume, path, &entry);
    return result == FAT_OK ? fat_remove(&volume, &entry) : result;
}

// Add a file with a long name, the way Windows stores it.
static void add_long_name(uint8_t* data, const char* name, const char* short_name) {
    static const int offsets[] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    int length = strlen(name), pieces = (length + 12) / 13;
    uint8_t sum = 0;
    while (data[0] != 0) data += 32;
    for (int i = 0; i < 11; i++) sum = (uint8_t) ((sum << 7) | (sum >> 1)) + (uint8_t) short_name[i];
    for (int piece = pieces; piece > 0; piece--, data += 32) {
        data[0] = piece | (piece == pieces ? 0x40 : 0);
        data[11] = 0x0F; data[13] = sum;
        for (int i = 0; i < 13; i++) {
            int at = (piece - 1) * 13 + i;
            put(data + offsets[i], at < length ? (uint8_t) name[at] : at == length ? 0 : 0xFFFF, 2);
        }
    }
    memcpy(data, short_name, 11);
    data[11] = 0x20;
}

static uint8_t* raw_root() {
    return disk + (volume.is_fat32 ? volume.data_start + (volume.root_cluster - 2) * volume.sectors_per_cluster : volume.root_start) * 512;
}

// ---- Tests ----

static void test_files(void (*new_volume)()) {
    struct FatEntry entry;
    char path[64];
    new_volume();

    uint32_t sizes[] = { 0, 1, 511, 512, 513, 1024, 5000, 300000 };
    for (int i = 0; i < 8; i++) {
        sprintf(path, "/file%d.txt", i);
        CHECK(make_file(path, sizes[i], i) == FAT_OK);
    }
    CHECK(fat_make_folder(&volume, "/Games") == FAT_OK);
    CHECK(fat_make_folder(&volume, "/games/old") == FAT_OK);
    CHECK(make_file("/GAMES/old/pong.bin", 7777, 9) == FAT_OK);

    // forget the caches, as if after a restart
    remount();
    for (int i = 0; i < 8; i++) {
        sprintf(path, "/FILE%d.TXT", i);
        check_file(path, sizes[i], i);
    }
    check_file("/games/old/pong.bin", 7777, 9);
    check_disk();
    CHECK(lost_clusters == 0);

    CHECK(make_file("/file1.txt", 5, 0) == FAT_EXISTS);
    CHECK(fat_make_folder(&volume, "/games") == FAT_EXISTS);
    CHECK(make_file("/none/a.txt", 5, 0) == FAT_NOT_FOUND);
    CHECK(make_file("/file1.txt/a.txt", 5, 0) == FAT_NOT_A_FOLDER);
    const char* bad[] = { "/a*.txt", "/a.", "/", "", "/a:b", "/a ", "/.", "/..", "/a\x7F", "/caf\xC3\xA9", "/a\n", "/what?", "/a\"b", "/a\\b", "/<a>", "/a|b" };
    for (int i = 0; i < 16; i++) CHECK(make_file(bad[i], 5, 0) == FAT_BAD_NAME);
    CHECK(remove_path("/games") == FAT_NOT_EMPTY);
    CHECK(remove_path("/") == FAT_NOT_EMPTY);
    CHECK(remove_path("/none") == FAT_NOT_FOUND);
    check_disk();
    CHECK(lost_clusters == 0);

    CHECK(remove_path("/games/old/pong.bin") == FAT_OK);
    CHECK(remove_path("/games/old") == FAT_OK);
    CHECK(remove_path("/games") == FAT_OK);
    CHECK(remove_path("/file7.txt") == FAT_OK);
    CHECK(fat_find(&volume, "/file7.txt", &entry) == FAT_NOT_FOUND);
    check_file("/file6.txt", 5000, 6);
    check_disk();
    CHECK(lost_clusters == 0);
}

static void test_big_folder(void (*new_volume)()) {
    char path[64];
    new_volume();
    CHECK(fat_make_folder(&volume, "/many") == FAT_OK);
    for (int i = 0; i < 700; i++) {
        sprintf(path, "/many/f%d", i);
        CHECK(make_file(path, i % 3, i) == FAT_OK);
    }
    for (int i = 0; i < 700; i += 2) {
        sprintf(path, "/many/f%d", i);
        CHECK(remove_path(path) == FAT_OK);
    }
    for (int i = 1; i < 700; i += 2) {
        sprintf(path, "/many/f%d", i);
        check_file(path, i % 3, i);
    }
    check_disk();
    CHECK(lost_clusters == 0);

    // the FAT16 root folder is a fixed size
    int i = 0;
    enum FatResult result = FAT_OK;
    while (i < 600 && result == FAT_OK) {
        sprintf(path, "/r%d", i++);
        result = make_file(path, 1, 0);
    }
    CHECK(result == (volume.is_fat32 ? FAT_OK : FAT_FULL));
    check_disk();
    CHECK(lost_clusters == 0);
}

static void test_full(void (*new_volume)()) {
    new_volume();
    CHECK(make_file("/keep.txt", 5000, 1) == FAT_OK);
    uint32_t too_big = (volume.num_clusters + 1) * volume.sectors_per_cluster * 512;
    CHECK(make_file("/big.bin", too_big, 2) == FAT_FULL);
    check_disk();
    CHECK(lost_clusters == 0); // the partial copy was removed
    CHECK(make_file("/big.bin", 3000000, 2) == FAT_OK);
    check_file("/big.bin", 3000000, 2);
    check_file("/keep.txt", 5000, 1);
}

static void test_long_names(void (*new_volume)()) {
    struct FatEntry entry;
    new_volume();
    CHECK(make_file("/a.txt", 10, 1) == FAT_OK);
    add_long_name(raw_root(), "My Holiday Photo List 2026.text", "MYHOLI~1TEX");
    remount();
    CHECK(fat_find(&volume, "/my holiday photo list 2026.TEXT", &entry) == FAT_OK);
    CHECK(strcmp(entry.name, "My Holiday Photo List 2026.text") == 0);
    CHECK(fat_find(&volume, "/myholi~1.tex", &entry) == FAT_OK);
    CHECK(make_file("/myholi~1.tex", 1, 1) == FAT_EXISTS);
    CHECK(remove_path("/My Holiday Photo List 2026.text") == FAT_OK);
    for (int i = 1; i <= 4; i++) CHECK(raw_root()[i * 32] == 0xE5);
    CHECK(make_file("/b.txt", 10, 2) == FAT_OK);
    check_file("/a.txt", 10, 1);
    check_file("/b.txt", 10, 2);

    // read-only files can't be deleted
    CHECK(fat_find(&volume, "/a.txt", &entry) == FAT_OK);
    CHECK(fat_set_read_only(&volume, &entry, true) == FAT_OK);
    CHECK(raw_root()[11] == 0x21);
    CHECK(remove_path("/a.txt") == FAT_READ_ONLY);
}

// What the short names look like, and that capital letters stay.
static void test_new_names(void (*new_volume)()) {
    static const char* const cases[][2] = {
        { "notes.txt", "notes.txt" }, { "README.TXT", "readme.txt" }, { "Makefile", "makefile" }, { "settings.json", "settin~1.jso" },
        { "settings.jsonx", "settin~2.jso" }, { ".config", "config~1" }, { "My Holiday Photo.text", "myholi~1.tex" }, { "a.tar.gz", "atar~1.gz" },
        { "c++ notes", "c__not~1" }, { "...x", "x~1" }, { "a b", "ab~1" }, { "thirteen char", "thirte~1" }, { "twenty six letters in here", "twenty~1" },
        { "file.a,b", "file~1.a_b" }, { "+", "_~1" }, { " first", "first~1" },
    };
    struct FatEntry entry;
    char path[300];
    new_volume();
    for (int i = 0; i < 16; i++) {
        sprintf(path, "/%s", cases[i][0]);
        CHECK(make_file(path, 600, i) == FAT_OK && make_file(path, 1, 0) == FAT_EXISTS);
    }
    remount();
    for (int i = 0; i < 16; i++) {
        sprintf(path, "/%s", cases[i][1]);
        check_file(path, 600, i);
        CHECK(fat_find(&volume, path, &entry) == FAT_OK && strcmp(entry.name, cases[i][0]) == 0 && strcmp(entry.short_name, cases[i][1]) == 0);
    }
    CHECK(make_file("/NOTES.txt", 1, 0) == FAT_EXISTS && make_file("/SETTIN~1.JSO", 1, 0) == FAT_EXISTS);

    // the longest name, and one more
    memset(path, 'x', sizeof(path)); path[0] = '/';
    path[256] = '\0'; CHECK(make_file(path, 700, 3) == FAT_OK); check_file(path, 700, 3);
    path[1] = 'y'; path[256] = 'x'; path[257] = '\0'; CHECK(make_file(path, 700, 3) == FAT_BAD_NAME);

    // other capital letters, longer, shorter, and replacing another
    const char* renames[] = { "/NOTES.TXT", "/Notes.txt", "/notes.txt", "/A much longer name for the notes.text", "/n", "/N" };
    sprintf(path, "%s", "/notes.txt");
    for (int i = 0; i < 6; i++) {
        CHECK(fat_find(&volume, path, &entry) == FAT_OK && fat_rename(&volume, &entry, renames[i], NULL) == FAT_OK);
        sprintf(path, "%s", renames[i]);
        struct FatEntry again;
        CHECK(fat_find(&volume, path, &again) == FAT_OK && strcmp(again.name, entry.name) == 0 && strcmp(again.short_name, entry.short_name) == 0 && strcmp(entry.name, path + 1) == 0);
        CHECK(again.first_index == entry.first_index && again.last_index == entry.last_index && again.cluster == entry.cluster && again.size == entry.size);
        check_file(path, 600, 0);
        check_disk();
    }
    CHECK(fat_rename(&volume, &entry, "/Makefile", NULL) == FAT_EXISTS);
    check_disk();
    CHECK(lost_clusters == 0);
}

// Many random names, compared with a list.
#define MAX_NAMES 120
static void random_name(char* name) {
    static const char* const starts[] = { "a", "A file ", "program", "Report 2026 ", ".", "x.y.", "A very long name that needs many pieces to be stored on the disk " };
    static const char* const ends[] = { "", ".txt", ".text", ".TXT", ".c", ".tar.gz", " copy" };
    sprintf(name, "%s%d%s", starts[rand() % 7], rand() % 40, ends[rand() % 7]);
    for (char* c = name; *c; c++) if (rand() % 20 == 0 && *c >= 'a' && *c <= 'z') *c -= 32;
}

static void test_random_names(void (*new_volume)()) {
    static struct { char name[100]; uint32_t size, seed; } files[MAX_NAMES];
    for (int round = 0; round < 12; round++) {
        const char* folder = round % 2 ? "/A Folder" : "";
        int count = 0;
        new_volume();
        srand(round);
        CHECK(fat_make_folder(&volume, "/A Folder") == FAT_OK);
        if (round % 3 == 0) { // what is after the end of a folder may be junk
            uint32_t index = 0; struct FatEntry entry;
            CHECK(fat_next_entry(&volume, 0, &index, &entry) == FAT_OK);
            for (int i = 33; i < 512 - 64; i++) raw_root()[64 + i] = 0x41;
            uint8_t* inside = disk + (volume.data_start + (entry.cluster - 2) * volume.sectors_per_cluster) * 512;
            for (int i = 96; i < 512; i++) inside[i] = 0x42;
            remount();
        }
        for (int step = 0; step < 500; step++) {
            char name[100], path[200], other[200];
            struct FatEntry entry;
            int found = -1;
            random_name(name);
            for (int i = 0; i < count; i++) if (same_name(files[i].name, name)) found = i;
            sprintf(path, "%s/%s", folder, name);
            int action = rand() % 4;
            if (action < 2 && count < MAX_NAMES) {
                uint32_t size = rand() % 2000;
                CHECK(make_file(path, size, step) == (found >= 0 ? FAT_EXISTS : FAT_OK));
                if (found < 0) { sprintf(files[count].name, "%s", name); files[count].size = size; files[count++].seed = step; }
            } else if (action == 2) {
                CHECK(remove_path(path) == (found >= 0 ? FAT_OK : FAT_NOT_FOUND));
                if (found >= 0) files[found] = files[--count];
            } else if (count > 0) {
                int from = rand() % count;
                sprintf(other, "%s/%s", folder, files[from].name);
                CHECK(fat_find(&volume, other, &entry) == FAT_OK);
                CHECK(fat_rename(&volume, &entry, path, NULL) == (found >= 0 && found != from ? FAT_EXISTS : FAT_OK));
                if (found < 0 || found == from) sprintf(files[from].name, "%s", name);
            }
            if (step % 50 == 49) {
                remount();
                check_disk();
                CHECK(lost_clusters == 0);
            }
        }
        struct FatEntry entry;
        uint32_t index = 0, in_folder = 0, place = 0;
        if (round % 2) { CHECK(fat_find(&volume, folder, &entry) == FAT_OK); place = entry.cluster; }
        while (fat_next_entry(&volume, place, &index, &entry) == FAT_OK) in_folder++;
        CHECK(in_folder == (uint32_t) count + (round % 2 ? 0 : 1));
        for (int i = 0; i < count; i++) {
            char path[200];
            sprintf(path, "%s/%s", folder, files[i].name);
            check_file(path, files[i].size, files[i].seed);
            CHECK(fat_find(&volume, path, &entry) == FAT_OK && strcmp(entry.name, files[i].name) == 0);
        }
    }
}

// Stop at every write while long names are made, changed and removed.
static void test_name_errors(void (*new_volume)()) {
    for (int before = 0; before < 16; before++) { // so the pieces are in one sector or in two
        for (int limit = 0; ; limit++) {
            struct FatEntry entry;
            char path[64];
            new_volume();
            for (int i = 0; i < before; i++) { sprintf(path, "/f%d", i); CHECK(make_file(path, 0, 0) == FAT_OK); }
            CHECK(make_file("/The old file with a name in pieces.text", 1500, 1) == FAT_OK);
            CHECK(make_file("/The other file that will be removed.text", 1500, 2) == FAT_OK);
            CHECK(make_file("/Keep this one as it is, please.text", 1500, 4) == FAT_OK);
            writes_left = limit;
            make_file("/The newest file, also with a long name.text", 1500, 3);
            if (fat_find(&volume, "/The old file with a name in pieces.text", &entry) == FAT_OK) fat_rename(&volume, &entry, "/Renamed, with another long name.text", NULL);
            remove_path("/The other file that will be removed.text");
            bool is_done = writes_left > 0;
            writes_left = -1;
            remount();

            check_file("/Keep this one as it is, please.text", 1500, 4);
            bool has_old = fat_find(&volume, "/The old file with a name in pieces.text", &entry) == FAT_OK;
            if (has_old) check_file("/The old file with a name in pieces.text", 1500, 1);
            if (fat_find(&volume, "/Renamed, with another long name.text", &entry) == FAT_OK) check_file("/Renamed, with another long name.text", 1500, 1);
            else CHECK(has_old);
            // whatever is there can be read, and new files still work
            uint32_t index = 0;
            while (fat_next_entry(&volume, 0, &index, &entry) == FAT_OK) CHECK(entry.size == 0 || entry.size == 1500);
            CHECK(make_file("/Something new after that.text", 900, 5) == FAT_OK);
            check_file("/Something new after that.text", 900, 5);
            check_file("/Keep this one as it is, please.text", 1500, 4);
            if (is_done) { check_disk(); CHECK(lost_clusters == 0); break; }
        }
    }
}

// Fail at every possible write: old files must survive, and the disk must
// never have two files sharing a cluster.
static void test_write_errors(void (*new_volume)()) {
    for (int limit = 0; ; limit++) {
        new_volume();
        CHECK(make_file("/keep.txt", 1500, 1) == FAT_OK);
        CHECK(make_file("/old.txt", 1500, 2) == FAT_OK);
        writes_left = limit;
        bool ok = make_file("/new.txt", 1500, 3) == FAT_OK;
        ok &= fat_make_folder(&volume, "/sub") == FAT_OK;
        ok &= remove_path("/old.txt") == FAT_OK;
        bool finished = writes_left > 0;
        writes_left = -1;
        remount();
        check_file("/keep.txt", 1500, 1);
        struct FatEntry entry;
        if (fat_find(&volume, "/new.txt", &entry) == FAT_OK) check_file("/new.txt", 1500, 3);
        if (finished) {
            CHECK(ok);
            check_disk();
            CHECK(lost_clusters == 0);
            return;
        }
    }
}

// Random damage may give errors, but must not crash, hang or write outside the
// disk.
static void test_damage(void (*new_volume)()) {
    for (int round = 0; round < 150; round++) {
        new_volume();
        CHECK(fat_make_folder(&volume, "/sub") == FAT_OK);
        CHECK(make_file("/sub/a.txt", 3000, 1) == FAT_OK);
        CHECK(make_file("/b.txt", 3000, 1) == FAT_OK);
        srand(round);
        uint64_t start = volume_start;
        uint64_t places[] = { start * 512, volume.fat_start * 512, raw_root() - disk, volume.data_start * 512 };
        for (int i = 0; i < 12; i++) {
            disk[places[rand() % (round % 2 ? 4 : 3)] + rand() % (round % 3 ? 64 : 512)] = rand() % 4 ? rand() : 0xFF * (rand() % 2);
        }
        if (!fat_mount(&volume, &device, start, device.num_sectors - start)) continue;
        struct FatEntry entry;
        struct FatFile file;
        uint32_t index = 0;
        while (fat_next_entry(&volume, 0, &index, &entry) == FAT_OK) {
            uint32_t length = 1;
            uint8_t data[512];
            fat_open(&volume, &entry, &file);
            for (int i = 0; i < 1000 && length > 0; i++) if (fat_read(&file, data, &length) != FAT_OK) break;
        }
        make_file("/sub/c.txt", 2000, 2);
        make_file("/d.txt", 2000, 2);
        fat_make_folder(&volume, "/sub/x");
        remove_path("/sub/a.txt");
        remove_path("/b.txt");
        remove_path("/sub");
    }
}

static void test_not_fat() {
    new_disk(16384);
    CHECK(!fat_mount(&volume, &device, 0, 16384));
    memset(disk, 0xFF, 16384 * 512);
    CHECK(!fat_mount(&volume, &device, 0, 16384));
    CHECK(!fat_mount(&volume, &device, 16384, 1));
    CHECK(fat_format(&device, 0, 16384));
    CHECK(!fat_mount(&volume, &device, 0, 1000)); // bigger than its partition
}

static void save(const char* folder, const char* name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    uint64_t start = volume_start;
    FILE* out = fopen(path, "wb");
    CHECK(out != NULL);
    fwrite(disk + start * 512, 512, device.num_sectors - start, out);
    fclose(out);
}

int main(int argc, char** argv) {
    void (*volumes[])() = { new_fat16, new_fat16_large_clusters, new_fat32, new_fat32_formatted };
    const char* names[] = { "fat16.img", "fat16big.img", "fat32.img", "fat32new.img" };

    test_not_fat();
    test_format_sizes();
    for (int i = 0; i < 4; i++) {
        test_big_folder(volumes[i]);
        if (i < 3) test_full(volumes[i]); // the last one is too big to fill quickly
        test_long_names(volumes[i]);
        test_new_names(volumes[i]);
        if (i < 3) test_random_names(volumes[i]);
        if (i < 2) test_name_errors(volumes[i]);
        test_write_errors(volumes[i]);
        test_damage(volumes[i]);
        test_files(volumes[i]);
        if (argc > 1 && i < 3) {
            CHECK(fat_make_folder(&volume, "/docs") == FAT_OK);
            CHECK(make_file("/docs/large.bin", 300000, 7) == FAT_OK);
            CHECK(make_file("/A long file name.text", 3000, 8) == FAT_OK);
            CHECK(make_file("/docs/Another Name That Needs Many Pieces, 2026.tar.gz", 5000, 9) == FAT_OK);
            CHECK(fat_make_folder(&volume, "/docs/Some Folder.d") == FAT_OK);
            CHECK(make_file("/docs/Some Folder.d/README", 10, 9) == FAT_OK);
            save(argv[1], names[i]);
        }
        printf("%s: all tests passed\n", names[i]);
    }

    CHECK(most_at_once == BLOCK_MOST_SECTORS);
    free(disk);
    return 0;
}
