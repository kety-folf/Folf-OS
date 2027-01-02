// Tests for exFAT drives. Runs on the build machine: make test
// Give it a folder to also save disk images there, with a list of what is on them.
#include "fat.h"
#include "string.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- A pretended disk ----

static uint8_t* disk;
static uint64_t disk_size;
static int writes_left = -1; // fail once this reaches 0; -1 never fails

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    if (sector >= device->num_sectors) return false;
    memcpy(data, disk + sector * 512, 512);
    return true;
}
static bool disk_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    if (sector >= device->num_sectors || count > device->num_sectors - sector) return false;
    memcpy(data, disk + sector * 512, count * 512);
    return true;
}
static uint64_t volume_start;
static bool is_table_or_root(uint64_t sector);
static bool is_dirty() { return disk[volume_start * 512 + 106] & 2; }
static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    CHECK(sector >= volume_start && sector < device->num_sectors);
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    // what is shared by all files can only change on a dirty drive
    if (volume_start + 128 <= sector && is_table_or_root(sector)) CHECK(is_dirty());
    memcpy(disk + sector * 512, data, 512);
    return true;
}
static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }
static struct BlockDevice device = { .read = disk_read, .read_many = disk_read_many, .write = disk_write, .flush = disk_flush };
static struct FatVolume volume;

static void put(uint8_t* data, uint64_t value, int size) { for (int i = 0; i < size; i++) data[i] = value >> 8 * i; }
static uint64_t get(const uint8_t* data, int size) { uint64_t value = 0; for (int i = 0; i < size; i++) value |= (uint64_t) data[i] << 8 * i; return value; }

static void new_disk(uint64_t sectors) {
    if (disk != NULL) munmap(disk, disk_size);
    disk_size = sectors * 512;
    disk = mmap(NULL, disk_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CHECK(disk != MAP_FAILED);
    device.num_sectors = sectors;
}

// ---- Making a drive, as Microsoft describes it ----

static uint32_t cluster_sectors, num_clusters, root;
static uint8_t* table;
static uint8_t* heap;
static uint8_t* at(uint32_t cluster) { CHECK(cluster >= 2 && cluster < num_clusters + 2); return heap + (uint64_t) (cluster - 2) * cluster_sectors * 512; }
static uint8_t* bitmap() { return at(2); }
static bool is_used(uint32_t cluster) { return bitmap()[(cluster - 2) / 8] >> (cluster - 2) % 8 & 1; }

static bool is_table_or_root(uint64_t sector) {
    const uint8_t* place = disk + sector * 512;
    return place < at(3) || (place >= at(root) && place < at(root) + cluster_sectors * 512);
}

static uint32_t sum32(const uint8_t* data, size_t size, bool is_boot) {
    uint32_t sum = 0;
    for (size_t i = 0; i < size; i++) if (!is_boot || (i != 106 && i != 107 && i != 112)) sum = (sum << 31 | sum >> 1) + data[i];
    return sum;
}

static void format(uint64_t start, uint64_t sectors, int shift) {
    new_disk(start + sectors);
    volume_start = start;
    cluster_sectors = 1 << shift;
    num_clusters = sectors / cluster_sectors; // a few too many, for the size of the table
    uint32_t table_size = ((uint64_t) (num_clusters + 2) * 4 + 511) / 512, before = 128 + table_size;
    before = (before + cluster_sectors - 1) / cluster_sectors * cluster_sectors;
    num_clusters = (sectors - before) / cluster_sectors;
    uint8_t* boot = disk + start * 512;
    memcpy(boot, "\xEB\x76\x90" "EXFAT   ", 11);
    put(boot + 64, start, 8); put(boot + 72, sectors, 8); put(boot + 80, 128, 4); put(boot + 84, table_size, 4);
    put(boot + 88, before, 4); put(boot + 92, num_clusters, 4); put(boot + 100, 0x12345678, 4); put(boot + 104, 0x100, 2);
    boot[108] = 9; boot[109] = shift; boot[110] = 1; boot[111] = 0x80; boot[112] = 0;
    put(boot + 510, 0xAA55, 2);
    for (int i = 1; i < 9; i++) put(boot + i * 512 + 508, 0xAA550000, 4);
    table = boot + 128 * 512;
    heap = boot + (uint64_t) before * 512;

    // the bitmap, the table of capital letters, and the root folder
    uint32_t bitmap_clusters = ((num_clusters + 7) / 8 + cluster_sectors * 512 - 1) / (cluster_sectors * 512);
    static uint8_t capitals[65536 * 2];
    size_t capitals_size = 0;
    for (int i = 0; i < 128; i++, capitals_size += 2) put(capitals + capitals_size, i >= 'a' && i <= 'z' ? i - 32 : i, 2);
    put(capitals + capitals_size, 0xFFFF, 2); put(capitals + capitals_size + 2, 65536 - 128, 2); // the rest stays as it is
    capitals_size += 4;
    uint32_t capitals_clusters = (capitals_size + cluster_sectors * 512 - 1) / (cluster_sectors * 512);
    uint32_t first[3] = { 2, 2 + bitmap_clusters, 2 + bitmap_clusters + capitals_clusters }, counts[3] = { bitmap_clusters, capitals_clusters, 1 };
    put(table, 0xFFFFFFF8, 4); put(table + 4, 0xFFFFFFFF, 4);
    for (int i = 0; i < 3; i++) for (uint32_t j = 0; j < counts[i]; j++) {
        uint32_t cluster = first[i] + j;
        put(table + cluster * 4, j + 1 < counts[i] ? cluster + 1 : 0xFFFFFFFF, 4);
        bitmap()[(cluster - 2) / 8] |= 1 << (cluster - 2) % 8;
    }
    root = first[2];
    put(boot + 96, root, 4);
    memcpy(at(first[1]), capitals, capitals_size);
    uint8_t* entry = at(root);
    entry[0] = 0x83; entry[1] = 4; put(entry + 2, 'T', 2); put(entry + 4, 'E', 2); put(entry + 6, 'S', 2); put(entry + 8, 'T', 2);
    entry[32] = 0x81; put(entry + 52, 2, 4); put(entry + 56, (num_clusters + 7) / 8, 8);
    entry[64] = 0x82; put(entry + 68, sum32(capitals, capitals_size, false), 4); put(entry + 84, first[1], 4); put(entry + 88, capitals_size, 8);
    for (int i = 0; i < 128; i++) put(boot + 11 * 512 + i * 4, sum32(boot, 11 * 512, true), 4);
    memcpy(boot + 12 * 512, boot, 12 * 512);
    CHECK(fat_mount(&volume, &device, start, sectors));
    CHECK(volume.is_exfat && volume.num_clusters == num_clusters);
}

static void remount() { CHECK(fat_mount(&volume, &device, volume_start, device.num_sectors - volume_start)); }

// ---- Checking a drive without the code that is tested ----

static uint8_t* seen;
static uint32_t num_lost;
static int num_torn;
static int num_runs;
static bool may_be_double = false; // a power cut can leave a renamed file with both names
static bool may_be_torn = false; // after a power cut, the size of a folder may be behind

static uint32_t claim(uint32_t first, uint64_t size, bool has_no_chain, bool is_folder, uint32_t* list, uint32_t most) {
    uint64_t bytes = cluster_sectors * 512, wanted = (size + bytes - 1) / bytes;
    uint32_t cluster = first, count = 0;
    while (count < wanted) {
        CHECK(cluster >= 2 && cluster < num_clusters + 2 && is_used(cluster) && (!seen[cluster] || may_be_double));
        seen[cluster] = 1;
        if (list != NULL) { CHECK(count < most); list[count] = cluster; }
        count++;
        cluster = has_no_chain ? cluster + 1 : get(table + (uint64_t) cluster * 4, 4);
    }
    if (!has_no_chain && wanted > 0) CHECK(cluster == 0xFFFFFFFF || (may_be_torn && is_folder));
    num_runs += has_no_chain && wanted > 1;
    return count;
}

static void check_folder(uint32_t* clusters, uint32_t count) {
    uint32_t per_cluster = cluster_sectors * 16, total = count * per_cluster;
    #define ENTRY(i) (at(clusters[(i) / per_cluster]) + (i) % per_cluster * 32)
    for (uint32_t i = 0; i < total; i++) {
        uint8_t* entry = ENTRY(i);
        if (entry[0] == 0) { for (; i < total; i++) CHECK(ENTRY(i)[0] == 0 || may_be_torn); return; }
        if (!(entry[0] & 0x80) || (entry[0] >= 0x81 && entry[0] <= 0x83)) continue;
        if (may_be_torn && entry[0] != 0x85) { num_torn++; continue; }
        CHECK(entry[0] == 0x85);
        uint8_t set[19 * 32];
        uint32_t length = entry[1] + 1, sum = 0, hash = 0;
        CHECK(length >= 3 && length <= 19 && i + length <= total);
        for (uint32_t j = 0; j < length; j++) memcpy(set + j * 32, ENTRY(i + j), 32);
        for (uint32_t j = 0; j < length * 32; j++) if (j != 2 && j != 3) sum = ((sum << 15 | sum >> 1) + set[j]) & 0xFFFF;
        CHECK(get(set + 2, 2) == sum && set[32] == 0xC0 && length == 2 + (set[35] + 14u) / 15);
        for (int j = 0; j < set[35]; j++) {
            uint8_t* letters = set + 64 + j / 15 * 32;
            CHECK(letters[0] == 0xC1);
            uint16_t letter = get(letters + 2 + j % 15 * 2, 2);
            letter = letter >= 'a' && letter <= 'z' ? letter - 32 : letter;
            hash = ((hash << 15 | hash >> 1) + (letter & 255)) & 0xFFFF; hash = ((hash << 15 | hash >> 1) + (letter >> 8)) & 0xFFFF;
        }
        CHECK(get(set + 36, 2) == hash);
        uint64_t size = get(set + 56, 8), written = get(set + 40, 8);
        bool is_folder = set[4] & 16, no_chain = set[33] & 2;
        CHECK(written <= size && (set[33] & 1) && (size > 0) == (get(set + 52, 4) != 0));
        if (is_folder) {
            uint32_t most = size / (cluster_sectors * 512), * list = malloc(most * 4);
            CHECK(size > 0 && size % (cluster_sectors * 512) == 0 && written == size);
            claim(get(set + 52, 4), size, no_chain, true, list, most);
            check_folder(list, most);
            free(list);
        } else {
            claim(get(set + 52, 4), size, no_chain, false, NULL, 0);
        }
        i += length - 1;
    }
}

static void check_disk() {
    static uint32_t list[100000];
    uint32_t count = 0;
    seen = calloc(num_clusters + 2, 1);
    num_lost = 0; num_runs = 0;
    for (uint32_t cluster = root; cluster != 0xFFFFFFFF; cluster = get(table + cluster * 4, 4)) {
        CHECK(is_used(cluster) && !seen[cluster] && count < 100000);
        seen[cluster] = 1;
        list[count++] = cluster;
    }
    claim(2, (num_clusters + 7) / 8, false, false, NULL, 0);
    claim(get(at(root) + 84, 4), get(at(root) + 88, 8), false, false, NULL, 0);
    check_folder(list, count);
    for (uint32_t i = 2; i < num_clusters + 2; i++) num_lost += is_used(i) && !seen[i];
    if (!may_be_torn) CHECK(num_lost == 0);
    uint32_t start = 2, num_free = 0, really = 0;
    while (start != 0) CHECK(fat_count_free(&volume, &start, 1000, &num_free) == FAT_OK);
    for (uint32_t i = 2; i < num_clusters + 2; i++) really += !is_used(i);
    CHECK(num_free == really);
    CHECK(get(disk + volume_start * 512 + 11 * 512, 4) == sum32(disk + volume_start * 512, 11 * 512, true));
    free(seen);
}

// ---- Files ----

static uint8_t byte_of(uint32_t seed, uint32_t i) { return (i * 31 + seed * 7 + (i >> 9) * 13) ^ (i >> 16); }

static enum FatResult make_file(const char* path, uint32_t size, uint32_t seed) {
    uint8_t* data = malloc(size + 1);
    for (uint32_t i = 0; i < size; i++) data[i] = byte_of(seed, i);
    enum FatResult result = fat_write_whole(&volume, path, data, size);
    free(data);
    return result;
}

static void check_file(const char* path, uint32_t size, uint32_t seed) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[512];
    uint32_t length, done = 0;
    if (fat_find(&volume, path, &entry) != FAT_OK) { printf("%s is missing\n", path); exit(1); }
    CHECK(entry.size == size && !entry.is_folder);
    fat_open(&volume, &entry, &file);
    while (true) {
        CHECK(fat_read(&file, data, &length) == FAT_OK);
        if (length == 0) break;
        for (uint32_t i = 0; i < length; i++) CHECK(data[i] == byte_of(seed, done + i));
        done += length;
    }
    CHECK(done == size);
    if (size > 0) {
        uint8_t* all = malloc((size + 511) / 512 * 512);
        struct FatChain chain = fat_chain_start(&volume, &entry);
        CHECK(fat_chain_read_many(&chain, 0, (size + 511) / 512, all) == FAT_OK);
        for (uint32_t i = 0; i < size; i++) CHECK(all[i] == byte_of(seed, i));
        free(all);
    }
}

// Other systems don't write the chain if the clusters are next to each other. Do that to
// something we wrote, and put junk where the chain was.
static bool turn_into_run(const char* path) {
    struct FatEntry entry;
    CHECK(fat_find(&volume, path, &entry) == FAT_OK);
    uint64_t bytes = cluster_sectors * 512, size = entry.is_folder ? entry.written : entry.size;
    uint32_t first = entry.cluster, count = (size + bytes - 1) / bytes;
    if (entry.cluster >> 32 || size == 0) return entry.cluster >> 32;
    for (uint32_t i = 0; i + 1 < count; i++) if (get(table + (first + i) * 4, 4) != first + i + 1) return false;
    for (uint32_t i = 0; i < count; i++) put(table + (first + i) * 4, i % 2 ? rand() : 0, 4);
    CHECK(fat_set_clean(&volume));
    remount();
    entry.cluster |= (uint64_t) count << 32;
    CHECK(fat_save_file(&volume, &entry, entry.cluster, entry.size) == FAT_OK);
    return true;
}

static void save(const char* folder, const char* name) {
    char path[300];
    if (folder == NULL) return;
    sprintf(path, "%s/%s", folder, name);
    FILE* file = fopen(path, "wb");
    CHECK(file != NULL && fwrite(disk + volume_start * 512, 512, device.num_sectors - volume_start, file) == device.num_sectors - volume_start);
    fclose(file);
}

// ---- Tests ----

static void test_names() {
    struct FatEntry entry;
    char path[300] = "/";
    for (int length = 1; length <= 255; length++) {
        for (int i = 0; i < length; i++) path[1 + i] = "aZ-b.C d9"[(i * 5 + length) % 9];
        if (path[length] == '.' || path[length] == ' ') path[length] = 'x';
        path[length + 1] = '\0';
        CHECK(make_file(path, length * 9, length) == FAT_OK);
        CHECK(fat_find(&volume, path, &entry) == FAT_OK && strcmp(entry.name, path + 1) == 0 && entry.changed == fat_date_now());
        check_file(path, length * 9, length);
        CHECK(make_file(path, 1, 1) == FAT_EXISTS);
        if (length % 3 == 0) CHECK(fat_remove(&volume, &entry) == FAT_OK && fat_find(&volume, path, &entry) == FAT_NOT_FOUND);
    }
    check_disk();
    CHECK(make_file("/a:b", 1, 1) == FAT_BAD_NAME && make_file("/End.", 1, 1) == FAT_BAD_NAME && make_file("/no/x", 1, 1) == FAT_NOT_FOUND);
    CHECK(make_file("/Same", 5, 1) == FAT_OK && fat_find(&volume, "/sAME", &entry) == FAT_OK);

    // only other capital letters, another name, and another folder
    CHECK(fat_rename(&volume, &entry, "/SAME", NULL) == FAT_OK && fat_find(&volume, "/same", &entry) == FAT_OK && strcmp(entry.name, "SAME") == 0);
    CHECK(fat_make_folder(&volume, "/Sub") == FAT_OK && fat_rename(&volume, &entry, "/Sub/Other name that is longer than before", NULL) == FAT_OK);
    check_file("/sub/other name that is longer than before", 5, 1);
    CHECK(fat_find(&volume, "/same", &entry) == FAT_NOT_FOUND);
    CHECK(fat_find(&volume, "/Sub", &entry) == FAT_OK && fat_remove(&volume, &entry) == FAT_NOT_EMPTY);
    CHECK(fat_make_folder(&volume, "/Sub/Deep") == FAT_OK && fat_find(&volume, "/Sub/Deep", &entry) == FAT_OK && fat_rename(&volume, &entry, "/Deep", NULL) == FAT_NOT_ALLOWED);
    CHECK(fat_rename(&volume, &entry, "/Sub/Deeper", NULL) == FAT_OK && make_file("/sub/deeper/x", 3, 3) == FAT_OK);
    CHECK(fat_set_read_only(&volume, &entry, false) == FAT_OK);

    // replacing, and protecting
    CHECK(make_file("/new", 70000, 4) == FAT_OK && make_file("/old", 9000, 5) == FAT_OK);
    struct FatEntry old;
    CHECK(fat_find(&volume, "/new", &entry) == FAT_OK && fat_find(&volume, "/old", &old) == FAT_OK);
    CHECK(fat_rename(&volume, &entry, "/old", &old) == FAT_OK);
    struct FatChain chain = fat_chain_start(&volume, &old);
    CHECK(fat_chain_cut(&chain, 0) == FAT_OK);
    check_file("/old", 70000, 4);
    CHECK(fat_find(&volume, "/old", &entry) == FAT_OK && fat_set_read_only(&volume, &entry, true) == FAT_OK);
    CHECK(fat_find(&volume, "/old", &entry) == FAT_OK && entry.is_read_only && fat_remove(&volume, &entry) == FAT_READ_ONLY);
    CHECK(fat_set_read_only(&volume, &entry, false) == FAT_OK && fat_set_date(&volume, &entry, 0x5A215A21) == FAT_OK); // entry still says read-only
    CHECK(fat_find(&volume, "/old", &entry) == FAT_OK && !entry.is_read_only && entry.changed == 0x5A215A21);
    check_disk();
}

static void test_runs() {
    struct FatEntry entry;
    uint8_t data[512];
    uint32_t sectors = cluster_sectors * 5 + 1;
    for (int action = 0; action < 6; action++) {
        CHECK(make_file("/run", sectors * 512 - 100, 1) == FAT_OK && turn_into_run("/run"));
        check_disk();
        CHECK(num_runs == 1);
        check_file("/run", sectors * 512 - 100, 1);
        CHECK(fat_find(&volume, "/run", &entry) == FAT_OK);
        struct FatChain chain = fat_chain_start(&volume, &entry);
        if (action == 1) { // make it longer
            for (uint32_t s = sectors - 1; s < sectors + 3 * cluster_sectors; s++) {
                for (int i = 0; i < 512; i++) data[i] = byte_of(1, s * 512 + i);
                CHECK(fat_chain_reserve(&chain, s) == FAT_OK && fat_chain_write(&chain, s, data) == FAT_OK);
            }
            entry.written = chain.written;
            CHECK(fat_save_file(&volume, &entry, chain.first_cluster, (sectors + 3 * cluster_sectors) * 512 - 7) == FAT_OK);
            check_file("/run", (sectors + 3 * cluster_sectors) * 512 - 7, 1);
        } else if (action == 2 || action == 3) { // shorter, also to nothing
            uint32_t size = action == 2 ? cluster_sectors * 512 * 2 + 1 : 0;
            CHECK(fat_chain_read(&chain, sectors - 1, data) == FAT_OK);
            CHECK(fat_save_file(&volume, &entry, size == 0 ? 0 : chain.first_cluster, size) == FAT_OK && fat_chain_cut(&chain, (size + 511) / 512) == FAT_OK);
            check_file("/run", size, 1);
        } else if (action == 4) {
            CHECK(fat_rename(&volume, &entry, "/Renamed run", NULL) == FAT_OK && fat_rename(&volume, &entry, "/run", NULL) == FAT_OK);
            check_file("/run", sectors * 512 - 100, 1);
        } else if (action == 5) { // in the middle
            for (int i = 0; i < 512; i++) data[i] = byte_of(1, 512 + i);
            CHECK(fat_chain_write(&chain, 1, data) == FAT_OK);
            check_file("/run", sectors * 512 - 100, 1);
        }
        check_disk();
        CHECK(fat_find(&volume, "/run", &entry) == FAT_OK && fat_remove(&volume, &entry) == FAT_OK);
        check_disk();
    }

    // a folder that is a run, and then grows
    CHECK(fat_make_folder(&volume, "/Folder") == FAT_OK);
    for (int i = 0; i < 100; i++) {
        char path[64];
        sprintf(path, "/Folder/File number %d of this folder", i);
        turn_into_run("/Folder");
        CHECK(make_file(path, i * 50, i) == FAT_OK);
        check_disk();
    }
    for (int i = 0; i < 100; i++) {
        char path[64];
        sprintf(path, "/folder/file number %d of this folder", i);
        check_file(path, i * 50, i);
    }
}

// A file that is bigger than what was written to it
static void test_unwritten() {
    struct FatEntry entry;
    uint8_t data[512];
    uint8_t all[40 * 512];
    for (int written = 0; written <= 5000; written += 250) {
        CHECK(make_file("/holes", 20000, 3) == FAT_OK && fat_find(&volume, "/holes", &entry) == FAT_OK);
        entry.written = written;
        CHECK(fat_save_file(&volume, &entry, entry.cluster, 20000) == FAT_OK && fat_find(&volume, "/holes", &entry) == FAT_OK && entry.written == (uint64_t) written);
        for (int action = 0; action < 2; action++) {
            struct FatFile file;
            uint32_t length, done = 0;
            fat_open(&volume, &entry, &file);
            while (fat_read(&file, data, &length) == FAT_OK && length > 0) {
                for (uint32_t i = 0; i < length; i++) CHECK(data[i] == (done + i < (uint32_t) written ? byte_of(3, done + i) : action == 1 && (done + i) / 512 == 20 ? 0xAB : 0));
                done += length;
            }
            CHECK(done == 20000);
            struct FatChain chain = fat_chain_start(&volume, &entry);
            CHECK(fat_chain_read_many(&chain, 0, 40, all) == FAT_OK);
            for (int i = 0; i < 20000; i++) CHECK(all[i] == (i < written ? byte_of(3, i) : action == 1 && i / 512 == 20 ? 0xAB : 0));
            if (action == 0) {
                memset(data, 0xAB, 512);
                CHECK(fat_chain_write(&chain, 20, data) == FAT_OK && chain.written == 21 * 512);
                entry.written = chain.written;
                CHECK(fat_save_file(&volume, &entry, chain.first_cluster, 20000) == FAT_OK && fat_find(&volume, "/holes", &entry) == FAT_OK);
            }
        }
        check_disk();
        CHECK(fat_remove(&volume, &entry) == FAT_OK);
    }
}

#define MOST_FILES 60
static struct { char path[90]; uint32_t size, seed; bool exists; } files[MOST_FILES];

static void test_random(int rounds, const char* folder, const char* name) {
    char path[300];
    memset(files, 0, sizeof(files));
    disk[volume_start * 512 + 106] = 0; // the tests before this left it dirty
    remount();
    CHECK(fat_make_folder(&volume, "/A") == FAT_OK && fat_make_folder(&volume, "/A/Second Folder") == FAT_OK);
    for (int round = 0; round < rounds; round++) {
        int i = rand() % MOST_FILES;
        struct FatEntry entry;
        static const char* const folders[] = { "", "/A", "/A/Second Folder" };
        sprintf(path, "%s/%.*s %d.txt", folders[rand() % 3], rand() % 40, "Some Long Name that has Many letters in it", rand());
        if (!files[i].exists) {
            uint32_t size = rand() % (rand() % 4 ? 3000 : 200000);
            enum FatResult result = make_file(path, size, round);
            CHECK(result == FAT_OK || result == FAT_FULL);
            if (result == FAT_OK) { sprintf(files[i].path, "%.89s", path); files[i].size = size; files[i].seed = round; files[i].exists = true; }
        } else {
            CHECK(fat_find(&volume, files[i].path, &entry) == FAT_OK);
            switch (rand() % 5) {
                case 0: CHECK(fat_remove(&volume, &entry) == FAT_OK); files[i].exists = false; break;
                case 1: if (fat_rename(&volume, &entry, path, NULL) == FAT_OK) sprintf(files[i].path, "%.89s", path); break;
                case 2: turn_into_run(files[i].path); break;
                case 3: turn_into_run(rand() % 2 ? "/A" : "/A/Second Folder"); break;
                case 4: {
                    struct FatChain chain = fat_chain_start(&volume, &entry);
                    uint32_t size = files[i].size + rand() % 30000;
                    for (uint32_t s = files[i].size / 512; s < (size + 511) / 512; s++) {
                        uint8_t data[512];
                        for (int j = 0; j < 512; j++) data[j] = byte_of(files[i].seed, s * 512 + j);
                        if (fat_chain_reserve(&chain, s) != FAT_OK) { size = s * 512; break; }
                        CHECK(fat_chain_write(&chain, s, data) == FAT_OK);
                    }
                    size = size < files[i].size ? files[i].size : size;
                    entry.written = chain.written;
                    CHECK(fat_save_file(&volume, &entry, chain.first_cluster, size) == FAT_OK);
                    files[i].size = size;
                }
            }
        }
        if (rand() % 3 == 0) { CHECK(fat_set_clean(&volume) && !is_dirty()); }
        if (round % 20 == 0) check_disk();
        if (round % 50 == 0) { CHECK(fat_set_clean(&volume)); remount(); }
    }
    check_disk();
    CHECK(fat_set_clean(&volume) && !is_dirty());
    FILE* list = NULL;
    if (folder != NULL) { sprintf(path, "%s/%s.txt", folder, name); list = fopen(path, "w"); }
    for (int i = 0; i < MOST_FILES; i++) if (files[i].exists) {
        check_file(files[i].path, files[i].size, files[i].seed);
        if (list != NULL) fprintf(list, "%u %u %s\n", files[i].size, files[i].seed, files[i].path);
    }
    if (list != NULL) fclose(list);
    save(folder, name);
}

// The power goes off after any number of writes
static void test_power_cuts() {
    static uint8_t before[8192 * 512];
    may_be_torn = true;
    for (int action = 0; action < 5; action++) for (int limit = 0; ; limit++) {
        struct FatEntry entry;
        char path[100];
        format(0, 8192, 1);
        CHECK(fat_make_folder(&volume, "/F") == FAT_OK);
        for (int i = 0; i < 9 + limit % 7; i++) { sprintf(path, "/F/A keeper %d", i); CHECK(make_file(path, 700, i) == FAT_OK); }
        CHECK(make_file("/F/Victim", 3000, 50) == FAT_OK);
        turn_into_run("/F");
        turn_into_run("/F/Victim");
        CHECK(fat_find(&volume, "/F/Victim", &entry) == FAT_OK);
        CHECK(is_dirty() && fat_set_clean(&volume) && !is_dirty());
        memcpy(before, disk, sizeof(before));
        writes_left = limit;
        enum FatResult result = action == 0 ? make_file("/F/Something new with a long name so it is in two sectors", 5000, 60) : action == 1 ? fat_remove(&volume, &entry)
            : action == 2 ? fat_rename(&volume, &entry, "/F/Another name for the victim, longer than before", NULL) : action == 3 ? fat_make_folder(&volume, "/F/Inside")
            : fat_set_date(&volume, &entry, 77);
        bool is_done = writes_left != 0;
        writes_left = -1;
        CHECK(!is_done || result == FAT_OK);
        // if anything else changed, the drive must say so
        bool was_dirty = is_dirty();
        before[106] = disk[106]; before[112] = disk[112];
        CHECK(was_dirty || memcmp(before, disk, sizeof(before)) == 0);
        CHECK(fat_set_clean(&volume));
        CHECK(is_dirty() == (was_dirty && result != FAT_OK)); // if something couldn't be written, it stays
        remount();
        may_be_double = action == 2;
        if (action != 4) check_disk(); // the checksum can be wrong between two sectors
        for (int i = 0; i < 9 + limit % 7; i++) { sprintf(path, "/F/A keeper %d", i); check_file(path, 700, i); }
        if (action == 0 || action == 3 || action == 4) check_file("/F/Victim", 3000, 50);
        if (action == 2) check_file(fat_find(&volume, "/F/Victim", &entry) == FAT_OK ? "/F/Victim" : "/F/Another name for the victim, longer than before", 3000, 50);
        if (is_done) break;
    }
    may_be_torn = false;
    may_be_double = false;
}

// When a drive says that it is dirty
static void test_dirty() {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[512] = { 1 };
    format(0, 8192, 1);
    disk[106] = 0x04; // other flags stay
    remount();
    CHECK(fat_set_clean(&volume) && disk[106] == 0x04 && disk[112] == 0);
    CHECK(fat_find(&volume, "/nothing", &entry) == FAT_NOT_FOUND && !is_dirty());
    CHECK(make_file("/a", 5000, 1) == FAT_OK && disk[106] == 0x06 && disk[112] == 0xFF);
    check_file("/a", 5000, 1);
    CHECK(fat_set_clean(&volume) && disk[106] == 0x04);

    // not while a file is being written
    fat_create(&volume, &file);
    CHECK(fat_write(&file, data, 512) == FAT_OK && fat_set_clean(&volume) && is_dirty());
    fat_cancel(&file);
    fat_cancel(&file);
    CHECK(fat_set_clean(&volume) && !is_dirty());
    fat_create(&volume, &file);
    CHECK(fat_write(&file, data, 512) == FAT_OK && fat_finish(&file, "/a") == FAT_EXISTS && fat_set_clean(&volume) && is_dirty());
    CHECK(fat_finish(&file, "/b") == FAT_OK && fat_set_clean(&volume) && !is_dirty());
    check_disk();

    // what was dirty before stays so, until something checks the drive
    disk[106] |= 2;
    remount();
    CHECK(make_file("/c", 5000, 1) == FAT_OK && fat_set_clean(&volume) && is_dirty());
    remount();
    CHECK(fat_set_clean(&volume) && is_dirty());
}

static void test_full() {
    struct FatEntry entry;
    format(63, 8192, 3);
    CHECK(make_file("/big", 8192 * 512, 1) == FAT_FULL);
    check_disk();
    int count = 0;
    char path[40];
    while (true) { sprintf(path, "/f%d", count); if (make_file(path, 10000, count) != FAT_OK) break; count++; }
    check_disk();
    for (int i = 0; i < count; i++) { sprintf(path, "/f%d", i); check_file(path, 10000, i); CHECK(fat_find(&volume, path, &entry) == FAT_OK && fat_remove(&volume, &entry) == FAT_OK); }
    check_disk();
}

// Bigger than FAT can have. Nearly all of it is only promised.
static void test_big() {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[512];
    uint32_t length;
    format(0, 20ull << 21, 8); // 20 GB, 128 KB clusters
    CHECK(make_file("/big", 1, 1) == FAT_OK && fat_find(&volume, "/big", &entry) == FAT_OK);
    uint32_t count = 6ull * 1024 * 1024 * 1024 / (128 * 1024);
    for (uint32_t i = 1; i < count; i++) bitmap()[(entry.cluster - 2 + i) / 8] |= 1 << (entry.cluster - 2 + i) % 8;
    remount();
    entry.cluster |= (uint64_t) count << 32;
    entry.size = 6ull * 1024 * 1024 * 1024 - 5;
    entry.written = entry.size;
    CHECK(fat_save_file(&volume, &entry, entry.cluster, entry.size) == FAT_OK);
    check_disk();
    CHECK(fat_find(&volume, "/BIG", &entry) == FAT_OK && entry.size == 6ull * 1024 * 1024 * 1024 - 5);
    at((uint32_t) entry.cluster + count - 1)[128 * 1024 - 6] = 0x77;
    fat_open(&volume, &entry, &file);
    uint64_t done = 0;
    while (true) { CHECK(fat_read(&file, data, &length) == FAT_OK); if (length == 0) break; done += length; if (done == entry.size) CHECK(length == 507 && data[506] == 0x77); }
    CHECK(done == entry.size);
    CHECK(fat_rename(&volume, &entry, "/Bigger", NULL) == FAT_OK && fat_find(&volume, "/bigger", &entry) == FAT_OK && entry.size == done);
    CHECK(make_file("/after", 300000, 2) == FAT_OK);
    check_file("/after", 300000, 2);
    CHECK(fat_remove(&volume, &entry) == FAT_OK);
    check_disk();
}

static void test_damage() {
    for (int round = 0; round < 3000; round++) {
        struct FatEntry entry;
        char path[40];
        uint32_t index = 0;
        format(0, 8192, round % 4);
        CHECK(fat_make_folder(&volume, "/F") == FAT_OK);
        for (int i = 0; i < 5; i++) { sprintf(path, "/F/file %d", i); CHECK(make_file(path, 2000, i) == FAT_OK); if (i % 2) turn_into_run(path); }
        CHECK(fat_find(&volume, "/F", &entry) == FAT_OK);
        uint8_t* places[] = { at(root), at(entry.cluster), table, bitmap() };
        for (int i = 0; i < 1 + round % 12; i++) places[rand() % 4][rand() % 700] = rand() % 2 ? rand() : 0;
        if (!fat_mount(&volume, &device, 0, 8192)) continue;
        for (int i = 0; i < 1000 && fat_next_entry(&volume, 0, &index, &entry) == FAT_OK; i++) CHECK(strlen(entry.name) < 256);
        for (int i = 0; i < 5; i++) {
            sprintf(path, "/F/file %d", i);
            if (fat_find(&volume, path, &entry) != FAT_OK) continue;
            struct FatFile file;
            uint8_t data[512];
            uint32_t length = 1;
            fat_open(&volume, &entry, &file);
            for (int j = 0; j < 100 && length > 0 && fat_read(&file, data, &length) == FAT_OK; j++) {}
            if (i % 2) fat_remove(&volume, &entry); else fat_rename(&volume, &entry, "/F/x", NULL);
        }
        make_file("/F/new", 3000, 1);
        fat_make_folder(&volume, "/G");
    }
    // the start of the drive
    for (int round = 0; round < 2000; round++) {
        format(0, 8192, 2);
        disk[rand() % (12 * 512)] ^= 1 << rand() % 8;
        fat_mount(&volume, &device, 0, 8192); // a wrong checksum
        for (int i = 0; i < 3; i++) disk[64 + rand() % 50] = rand();
        for (int i = 0; i < 128; i++) put(disk + 11 * 512 + i * 4, sum32(disk, 11 * 512, true), 4);
        if (fat_mount(&volume, &device, 0, 8192)) { uint32_t index = 0; struct FatEntry entry; fat_next_entry(&volume, 0, &index, &entry); }
    }
}

int main(int argc, char** argv) {
    const char* folder = argc > 1 ? argv[1] : NULL;
    srand(1);
    for (int shift = 0; shift <= 6; shift += 2) {
        char name[40];
        format(shift * 100, shift < 4 ? 40000 : 200000, shift);
        check_disk();
        test_runs();
        test_unwritten();
        sprintf(name, "exfat%d.img", shift);
        format(shift * 100, shift < 4 ? 20000 : 100000, shift);
        test_names();
        test_random(1500, folder, name);
    }
    test_full();
    test_dirty();
    test_power_cuts();
    test_big();
    test_damage();
    printf("All exFAT tests passed\n");
    return 0;
}
