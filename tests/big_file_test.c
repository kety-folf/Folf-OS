// Tests for files over 4 GB, on a pretend disk that only remembers sectors with something
// in them. Runs on the build machine: make test
#include "exfat.h"
#include "location.h"
#include "memory.h"
#include "new_file.h"
#include "random.h"
#include "shared_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

char* strcpy(char* to, const char* from);

#define GB (1ull << 30)
#define DISK_SECTORS (12 * GB / 512)

// ---- The disk, in pieces of 64 KB that exist once something is in them ----

#define PIECE 65536
static uint8_t* pieces[DISK_SECTORS * 512 / PIECE];
static bool has_something(const uint8_t* data) {
    for (int i = 0; i < 64; i++) { uint64_t word; memcpy(&word, data + i * 8, 8); if (word != 0) return true; }
    return false;
}
static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    CHECK(sector < device->num_sectors);
    const uint8_t* piece = pieces[sector / 128];
    if (piece == NULL) memset(data, 0, 512); else memcpy(data, piece + sector % 128 * 512, 512);
    return true;
}
static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    CHECK(sector < device->num_sectors);
    uint8_t** piece = &pieces[sector / 128];
    if (*piece == NULL) {
        if (!has_something(data)) return true;
        *piece = calloc(1, PIECE);
    }
    memcpy(*piece + sector % 128 * 512, data, 512);
    return true;
}
static bool disk_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    CHECK(count > 0 && count <= BLOCK_MOST_SECTORS);
    for (uint32_t i = 0; i < count; i++) disk_read(device, sector + i, (uint8_t*) data + i * 512);
    return true;
}
static uint64_t most_together;
static bool disk_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    CHECK(count > 0 && count <= BLOCK_MOST_SECTORS);
    for (uint32_t i = 0; i < count; i++) disk_write(device, sector + i, (const uint8_t*) data + i * 512);
    most_together = count > most_together ? count : most_together;
    return true;
}
static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }
static struct BlockDevice disk = { .num_sectors = DISK_SECTORS, .read = disk_read, .write = disk_write, .flush = disk_flush, .read_many = disk_read_many, .write_many = disk_write_many };

void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* memory) { free(memory); }
void random_bytes(uint8_t* data, size_t size) { while (size-- > 0) *data++ = rand(); }

// ---- Tests ----

static struct Drive drive = { .name = "hd0" };
#define CHUNK (1 << 20)
static uint8_t chunk[CHUNK], expected[CHUNK];

// Each MB starts with its number, and the rest is zeros, so that most is never kept.
static void fill(uint8_t* data, uint64_t number) { memset(data, 0, 512); memcpy(data, &number, 8); data[511] = 0xA5; }

static struct SharedFile* open_it(const char* path) {
    struct Location place = { .drive = &drive };
    enum FatResult result;
    strcpy(place.path, path);
    struct SharedFile* file = shared_file_open(&place, &result);
    CHECK(file != NULL && result == FAT_OK);
    return file;
}
static uint64_t size_of(const char* path) { struct FatEntry entry; CHECK(fat_find(&drive.volume, path, &entry) == FAT_OK); return entry.size; }
static uint32_t count_free() {
    uint32_t start = 2, sum = 0;
    while (start != 0) CHECK(fat_count_free(&drive.volume, &start, 1 << 20, &sum) == FAT_OK);
    return sum;
}

static void read_all(const char* path, uint64_t megabytes, uint64_t rest) {
    struct SharedFile* file = open_it(path);
    uint32_t done;
    CHECK(shared_file_size(file) == megabytes * CHUNK + rest);
    memset(expected, 0, CHUNK);
    for (uint64_t i = 0; i < megabytes; i++) {
        CHECK(shared_file_read(file, i * CHUNK, chunk, CHUNK, &done) == FAT_OK && done == CHUNK);
        fill(expected, i);
        CHECK(memcmp(chunk, expected, CHUNK) == 0);
    }
    CHECK(shared_file_read(file, megabytes * CHUNK, chunk, CHUNK, &done) == FAT_OK && done == rest);
    // around 4 GB, and not at the start of a sector
    for (uint64_t at = 4 * GB - 700; at < 4 * GB + 700; at += 13) {
        uint8_t some[20];
        uint64_t number = 4096;
        CHECK(shared_file_read(file, at, some, 20, &done) == FAT_OK && done == 20);
        for (uint64_t j = 0; j < 20; j++) {
            uint8_t want = at + j >= 4 * GB && at + j < 4 * GB + 8 ? ((uint8_t*) &number)[at + j - 4 * GB] : at + j == 4 * GB + 511 ? 0xA5 : 0;
            CHECK(some[j] == want);
        }
    }
    CHECK(shared_file_close(file) == FAT_OK);
}

static void test_exfat() {
    CHECK(exfat_format(&disk, 0, DISK_SECTORS, 1) && fat_mount(&drive.volume, &disk, 0, DISK_SECTORS) && drive.volume.is_exfat);
    uint32_t free_before = count_free();

    // made at once, as our own programs do
    static struct NewFile made;
    new_file_start(&made, &drive.volume);
    memset(chunk, 0, CHUNK);
    for (uint64_t i = 0; i < 4200; i++) { fill(chunk, i); CHECK(new_file_add(&made, chunk, CHUNK) == FAT_OK); }
    CHECK(new_file_add(&made, chunk, 100) == FAT_OK && made.size == 4200ull * CHUNK + 100);
    CHECK(new_file_finish(&made, "/Made.bin") == FAT_OK);
    read_all("/Made.bin", 4200, 100);

    // changed in place, as Linux programs do
    struct SharedFile* file = open_it("/Made.bin");
    uint32_t done;
    uint64_t end = shared_file_size(file);
    CHECK(shared_file_write(file, 4 * GB + 300000, (const uint8_t*) "fox", 3, &done) == FAT_OK && done == 3);
    CHECK(shared_file_write(file, end, (const uint8_t*) "end", 3, &done) == FAT_OK && shared_file_size(file) == end + 3);
    CHECK(shared_file_close(file) == FAT_OK && size_of("/Made.bin") == end + 3);
    CHECK(fat_mount(&drive.volume, &disk, 0, DISK_SECTORS)); // as after a restart
    file = open_it("/Made.bin");
    CHECK(shared_file_read(file, 4 * GB + 300000, chunk, 4, &done) == FAT_OK && memcmp(chunk, "fox", 4) == 0);
    CHECK(shared_file_read(file, 300000, chunk, 3, &done) == FAT_OK && memcmp(chunk, "\0\0\0", 3) == 0); // not 4 GB earlier
    CHECK(shared_file_read(file, end, chunk, 9, &done) == FAT_OK && done == 3 && memcmp(chunk, "end", 3) == 0);

    // not bigger than the drive
    CHECK(shared_file_write(file, fat_most_size(&drive.volume), (const uint8_t*) "x", 1, &done) == FAT_TOO_BIG && done == 0);
    CHECK(shared_file_write(file, UINT64_MAX - 1, (const uint8_t*) "xyz", 3, &done) == FAT_TOO_BIG);

    // smaller, first still above 4 GB
    CHECK(shared_file_cut(file, 4 * GB + 9) == FAT_OK && shared_file_size(file) == 4 * GB + 9 && size_of("/Made.bin") == 4 * GB + 9);
    uint32_t cluster = drive.volume.sectors_per_cluster * 512;
    CHECK(count_free() == free_before - (4 * GB / cluster + 1));
    CHECK(shared_file_read(file, 4 * GB, chunk, 100, &done) == FAT_OK && done == 9 && chunk[1] == 4096 >> 8);
    CHECK(shared_file_cut(file, 5) == FAT_OK && count_free() == free_before - 1);
    CHECK(shared_file_close(file) == FAT_OK);
    struct FatEntry entry;
    CHECK(fat_find(&drive.volume, "/Made.bin", &entry) == FAT_OK && fat_remove(&drive.volume, &entry) == FAT_OK && count_free() == free_before);
}

static void test_fat() {
    for (size_t i = 0; i < sizeof(pieces) / sizeof(pieces[0]); i++) { free(pieces[i]); pieces[i] = NULL; }
    CHECK(fat_format(&disk, 0, DISK_SECTORS) && fat_mount(&drive.volume, &disk, 0, DISK_SECTORS) && !drive.volume.is_exfat);
    CHECK(fat_most_size(&drive.volume) == UINT32_MAX);
    uint32_t free_before = count_free();

    static struct NewFile made;
    enum FatResult result = FAT_OK;
    uint64_t i = 0;
    new_file_start(&made, &drive.volume);
    memset(chunk, 0, CHUNK);
    while (result == FAT_OK) { CHECK(i <= 4096); result = new_file_add(&made, chunk, CHUNK); i++; }
    CHECK(result == FAT_TOO_BIG && i == 4096);
    new_file_cancel(&made);
    CHECK(count_free() == free_before);

    CHECK(fat_write_whole(&drive.volume, "/a", chunk, 5) == FAT_OK);
    struct SharedFile* file = open_it("/a");
    uint32_t done;
    CHECK(shared_file_write(file, 4 * GB - 1, chunk, 1, &done) == FAT_TOO_BIG && shared_file_size(file) == 5);
    CHECK(shared_file_close(file) == FAT_OK);
}

// Random writes of all sizes to two files at once, so that their clusters are mixed, and the
// same to plain memory. The drive gets full sometimes.
#define MODEL (3 << 20)
static uint8_t models[2][MODEL];
static int full;
static void test_random(bool is_exfat, bool has_many, uint64_t sectors) {
    for (size_t i = 0; i < sizeof(pieces) / sizeof(pieces[0]); i++) { free(pieces[i]); pieces[i] = NULL; }
    disk.write_many = has_many ? disk_write_many : NULL;
    disk.read_many = has_many ? disk_read_many : NULL;
    CHECK(is_exfat ? exfat_format(&disk, 100, sectors, 1) : fat_format(&disk, 100, sectors));
    CHECK(fat_mount(&drive.volume, &disk, 100, sectors));
    uint32_t free_before = count_free();
    struct SharedFile* files[2];
    uint64_t lengths[2] = { 0, 0 };
    memset(models, 0, sizeof(models));
    CHECK(fat_write_whole(&drive.volume, "/0", chunk, 0) == FAT_OK && fat_write_whole(&drive.volume, "/1", chunk, 0) == FAT_OK);
    for (int i = 0; i < 2; i++) files[i] = open_it(i == 0 ? "/0" : "/1");

    for (int turn = 0; turn < 1500; turn++) {
        int i = rand() % 2;
        uint32_t done, size = rand() % 3 == 0 ? rand() % 200000 : rand() % 3000;
        uint64_t position = rand() % 3 == 0 ? lengths[i] : rand() % (lengths[i] + 1);
        if (rand() % 2 == 0) position = position / 512 * 512;
        if (position + size > MODEL) size = MODEL - position;
        if (rand() % (sectors < 12000 && full < 100 ? 400 : 40) == 0) {
            CHECK(shared_file_cut(files[i], position) == FAT_OK);
            memset(models[i] + position, 0, MODEL - position);
            lengths[i] = position;
        } else if (rand() % 3 == 0) {
            CHECK(shared_file_read(files[i], position, chunk, size, &done) == FAT_OK && done == (size < lengths[i] - position ? size : lengths[i] - position));
            CHECK(memcmp(chunk, models[i] + position, done) == 0);
        } else {
            for (uint32_t j = 0; j < size; j++) chunk[j] = rand();
            enum FatResult result = shared_file_write(files[i], position, chunk, size, &done);
            CHECK(result == FAT_OK ? done == size : result == FAT_FULL && done < size);
            full += result == FAT_FULL;
            memcpy(models[i] + position, chunk, done);
            if (position + done > lengths[i]) lengths[i] = position + done;
        }
        CHECK(shared_file_size(files[i]) == lengths[i]);
        if (rand() % 100 == 0) { CHECK(shared_file_close(files[i]) == FAT_OK); files[i] = open_it(i == 0 ? "/0" : "/1"); }
    }
    for (int i = 0; i < 2; i++) CHECK(shared_file_close(files[i]) == FAT_OK);
    CHECK(fat_mount(&drive.volume, &disk, 100, sectors));

    // and new files, in pieces of any number of sectors
    for (int i = 0; i < 2; i++) {
        struct FatEntry entry;
        struct FatFile file;
        uint32_t length;
        CHECK(fat_find(&drive.volume, i == 0 ? "/0" : "/1", &entry) == FAT_OK && entry.size == lengths[i]);
        fat_open(&drive.volume, &entry, &file);
        for (uint64_t at = 0; at < lengths[i]; at += length) CHECK(fat_read(&file, chunk, &length) == FAT_OK && length > 0 && memcmp(chunk, models[i] + at, length) == 0);
        CHECK(fat_remove(&drive.volume, &entry) == FAT_OK);
    }
    CHECK(count_free() == free_before);
    for (int turn = 0; turn < 20; turn++) {
        struct FatFile made;
        struct FatEntry entry;
        uint32_t size = rand() % (1 << 20), done;
        for (uint32_t j = 0; j < size; j++) models[0][j] = rand();
        fat_create(&drive.volume, &made);
        for (uint32_t at = 0; at < size;) {
            uint32_t part = (1 + rand() % 300) * 512;
            part = part < size - at ? part : size - at;
            CHECK(fat_write_many(&made, models[0] + at, part) == FAT_OK);
            at += part;
        }
        CHECK(fat_finish(&made, "/new") == FAT_OK);
        struct SharedFile* file = open_it("/new");
        CHECK(shared_file_read(file, 0, chunk, CHUNK, &done) == FAT_OK && done == size && memcmp(chunk, models[0], size) == 0);
        CHECK(shared_file_close(file) == FAT_OK && fat_find(&drive.volume, "/new", &entry) == FAT_OK && fat_remove(&drive.volume, &entry) == FAT_OK);
    }
    CHECK(count_free() == free_before);
}

int main() {
    for (int i = 0; i < 12; i++) test_random(i % 2 == 0, i % 4 < 2, i < 8 ? 40000 : 8192);
    CHECK(most_together > 1 && full > 10);
    disk.write_many = disk_write_many;
    disk.read_many = disk_read_many;
    test_exfat();
    test_fat();
    printf("big file tests passed\n");
    return 0;
}
