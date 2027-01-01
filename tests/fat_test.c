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
    const char* bad[] = { "/toolongname.txt", "/a.text", "/a.b.c", "/.txt", "/a b.txt", "/a*.txt", "/a.", "/", "", "/a:b" };
    for (int i = 0; i < 10; i++) CHECK(make_file(bad[i], 5, 0) == FAT_BAD_NAME);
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
        test_write_errors(volumes[i]);
        test_damage(volumes[i]);
        test_files(volumes[i]);
        if (argc > 1 && i < 3) {
            CHECK(fat_make_folder(&volume, "/docs") == FAT_OK);
            CHECK(make_file("/docs/large.bin", 300000, 7) == FAT_OK);
            add_long_name(raw_root(), "A long file name.text", "ALONGF~1TEX");
            save(argv[1], names[i]);
        }
        printf("%s: all tests passed\n", names[i]);
    }

    free(disk);
    return 0;
}
