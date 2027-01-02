// Tests for the swap file: its places, and the file on a drive. Runs on the build machine: make test
#include "disk_cache.h"
#include "drives.h"
#include "exfat.h"
#include "fat.h"
#include "memory.h"
#include "pages.h"
#include "shared_files.h"
#include "string.h"
#include "swap.h"
#include "user_memory.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define DISK_SECTORS 1000000 // 488 MB
#define SIZE (100ull << 20)

static uint8_t* contents;
static bool is_broken = false;
static bool is_interrupted = false;
static bool can_bring_back = true;
static int pieces_in_use = 0;
static uint32_t last_percent;

void* memory_alloc(size_t size) { pieces_in_use++; return calloc(1, size); }
void memory_free(void* data) { pieces_in_use -= data != NULL; free(data); }
void* pages_alloc(size_t count) { pieces_in_use++; return malloc(count * PAGE_SIZE); }
void pages_free(void* data, size_t count) { (void) count; pieces_in_use--; free(data); }
uint64_t pages_total() { return 30000; }
void tasks_yield() { }
bool tasks_is_interrupted() { return is_interrupted; }
bool user_memory_bring_back() { return can_bring_back; }
struct BlockDevice* disk_cache_real(const struct BlockDevice* cached) { return (struct BlockDevice*) cached; }
enum FatResult shared_files_remove(struct Drive* drive, const struct FatEntry* entry) { return fat_remove(&drive->volume, entry); }

static bool disk_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    (void) device;
    CHECK(count >= 1 && count <= BLOCK_MOST_SECTORS && sector + count <= DISK_SECTORS);
    memcpy(data, contents + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return !is_broken;
}
static bool disk_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    (void) device;
    CHECK(count >= 1 && count <= BLOCK_MOST_SECTORS && sector + count <= DISK_SECTORS);
    if (is_broken) return false;
    memcpy(contents + sector * SECTOR_SIZE, data, count * SECTOR_SIZE);
    return true;
}
static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) { return disk_read_many(device, sector, 1, data); }
static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) { return disk_write_many(device, sector, 1, data); }
static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }

static void tell(uint32_t percent) {
    CHECK(percent < 100 && percent >= last_percent);
    last_percent = percent;
}

static bool is_there(struct Drive* drive, const char* path) {
    struct FatEntry entry;
    return fat_find(&drive->volume, path, &entry) == FAT_OK;
}

static void test_places() {
    uint32_t first;
    static uint8_t expected[SWAP_MOST_AT_ONCE * PAGE_SIZE];
    uint32_t total = swap_total();
    uint32_t taken = 0;

    // what goes in comes out, also across two pieces
    CHECK(swap_used() == 0 && swap_available() == total);
    for (int i = 0; i < 2000; i++) {
        uint32_t count = swap_take(1 + i % SWAP_MOST_AT_ONCE, &first);
        CHECK(count > 0 && first > 0);
        memset(swap_buffer(), i % 251 + 1, count * PAGE_SIZE);
        memcpy(swap_buffer(), &i, sizeof(i));
        memcpy(expected, swap_buffer(), count * PAGE_SIZE);
        CHECK(swap_write(first, count));
        memset(swap_buffer(), 0, count * PAGE_SIZE);
        CHECK(swap_read(first, count) && memcmp(swap_buffer(), expected, count * PAGE_SIZE) == 0);
        CHECK(swap_used() == count);
        for (uint32_t j = 0; j < count; j++) swap_give_back(first + j);
    }
    CHECK(swap_used() == 0);

    // a place for two programs
    CHECK(swap_take(1, &first) == 1 && swap_share(first));
    swap_give_back(first);
    CHECK(swap_used() == 1);
    swap_give_back(first);
    CHECK(swap_used() == 0);
    CHECK(swap_take(1, &first) == 1);
    int shares = 1;
    while (swap_share(first)) shares++;
    CHECK(shares == 254);
    while (shares-- > 0) swap_give_back(first);
    CHECK(swap_used() == 0);

    // all of it, and every place only once
    uint8_t* seen = calloc(1, SIZE / PAGE_SIZE);
    for (uint32_t count; (count = swap_take(7, &first)) > 0; taken += count) {
        for (uint32_t i = first; i < first + count; i++) CHECK(!seen[i]++ && i > 0);
    }
    CHECK(taken == total && swap_available() == 0);
    for (uint32_t i = 0; i < SIZE / PAGE_SIZE; i++) if (seen[i]) swap_give_back(i);
    free(seen);
    CHECK(swap_used() == 0 && swap_available() == total);
}

static void test_drive(bool is_exfat) {
    static struct BlockDevice disk = { .num_sectors = DISK_SECTORS, .read = disk_read, .write = disk_write, .read_many = disk_read_many, .write_many = disk_write_many, .flush = disk_flush };
    static struct Drive drive;
    static uint8_t data[300000];
    struct FatEntry entry;
    char name[] = "/a0";

    memset(contents, 0xEE, (size_t) DISK_SECTORS * SECTOR_SIZE);
    memset(&drive, 0, sizeof(drive));
    memcpy(drive.name, "hd0", 4);
    CHECK(is_exfat ? exfat_format(&disk, 100, DISK_SECTORS - 100, 5) : fat_format(&disk, 100, DISK_SECTORS - 100));
    CHECK(fat_mount(&drive.volume, &disk, 100, DISK_SECTORS - 100));

    // holes, so that it is in pieces
    for (int i = 0; i < 20; i++) {
        name[2] = 'a' + i;
        CHECK(fat_write_whole(&drive.volume, name, data, sizeof(data)) == FAT_OK);
    }
    for (int i = 0; i < 20; i += 2) {
        name[2] = 'a' + i;
        CHECK(fat_find(&drive.volume, name, &entry) == FAT_OK && fat_remove(&drive.volume, &entry) == FAT_OK);
    }
    CHECK(fat_mount(&drive.volume, &disk, 100, DISK_SECTORS - 100));

    int before = pieces_in_use;
    swap_start(&drive);
    CHECK(!swap_is_on() && swap_available() == 0 && swap_most_size() > 300ull << 20 && swap_most_size() < 488ull << 20);
    CHECK(swap_good_size() >= SWAP_LEAST_SIZE && swap_good_size() <= swap_most_size());
    CHECK(swap_change(1 << 20, NULL) == SWAP_BAD_SIZE && swap_change(1ull << 30, NULL) == SWAP_NO_SPACE && !is_there(&drive, SWAP_PATH));
    last_percent = 0;
    CHECK(swap_change(SIZE + 12345, tell) == SWAP_FINE && last_percent > 90);
    CHECK(swap_is_on() && swap_total() == SIZE / PAGE_SIZE - 1);
    CHECK(is_there(&drive, SWAP_PATH) && !is_there(&drive, SWAP_NEW_PATH));
    test_places();

    // nothing else may change it
    struct FatEntry other;
    CHECK(fat_find(&drive.volume, SWAP_PATH, &entry) == FAT_OK && entry.size == SIZE);
    CHECK(fat_remove(&drive.volume, &entry) == FAT_NOT_ALLOWED);
    CHECK(fat_rename(&drive.volume, &entry, "/other", NULL) == FAT_NOT_ALLOWED);
    CHECK(fat_find(&drive.volume, "/ab", &other) == FAT_OK);
    CHECK(fat_rename(&drive.volume, &other, SWAP_PATH, &entry) == FAT_NOT_ALLOWED);
    CHECK(fat_write_whole(&drive.volume, SWAP_PATH, data, 100) != FAT_OK);
    struct FatChain chain = fat_chain_start(&drive.volume, &entry);
    CHECK(fat_chain_write(&chain, 5, data) == FAT_NOT_ALLOWED && fat_chain_write_many(&chain, 5, 8, data) == FAT_NOT_ALLOWED);
    CHECK(fat_chain_cut(&chain, 1) == FAT_NOT_ALLOWED && fat_chain_free(&chain) == FAT_NOT_ALLOWED);
    CHECK(fat_rename(&drive.volume, &other, "/still", NULL) == FAT_OK);

    // other files don't get in its way
    uint32_t first;
    CHECK(swap_take(16, &first) == 16);
    memset(swap_buffer(), 0x5A, 16 * PAGE_SIZE);
    CHECK(swap_write(first, 16));
    for (int i = 0; i < 20; i += 2) {
        name[2] = 'a' + i;
        CHECK(fat_write_whole(&drive.volume, name, data, sizeof(data)) == FAT_OK);
    }
    CHECK(swap_read(first, 16) && swap_buffer()[0] == 0x5A && swap_buffer()[16 * PAGE_SIZE - 1] == 0x5A);

    // it stays on if programs need it
    can_bring_back = false;
    CHECK(swap_change(0, NULL) == SWAP_STILL_NEEDED && swap_is_on() && swap_available() > 0);
    can_bring_back = true;

    // a restart
    swap_close();
    fat_keep_file(NULL, NULL);
    CHECK(pieces_in_use == before && !swap_is_on());
    CHECK(fat_mount(&drive.volume, &disk, 100, DISK_SECTORS - 100));
    swap_start(&drive);
    CHECK(swap_is_on() && swap_used() == 0 && swap_total() == SIZE / PAGE_SIZE - 1);

    // a disk with errors isn't used for more
    CHECK(swap_take(1, &first) == 1);
    is_broken = true;
    CHECK(!swap_write(first, 1) && swap_available() == 0 && swap_total() > 0);
    is_broken = false;
    swap_give_back(first);

    // another size, and off
    CHECK(swap_change(SIZE * 2, NULL) == SWAP_FINE && swap_total() == SIZE * 2 / PAGE_SIZE - 1);
    CHECK(swap_change(0, NULL) == SWAP_FINE && !swap_is_on() && !is_there(&drive, SWAP_PATH) && pieces_in_use == before);

    // stopped halfway: all space is free again
    uint64_t most = swap_most_size();
    is_interrupted = true;
    CHECK(swap_change(SIZE, NULL) == SWAP_STOPPED && !is_there(&drive, SWAP_NEW_PATH) && !is_there(&drive, SWAP_PATH));
    is_interrupted = false;
    CHECK(swap_most_size() == most);

    // the power went off while it was made, or the file is from somebody else
    CHECK(fat_write_whole(&drive.volume, SWAP_NEW_PATH, data, 1000) == FAT_OK);
    swap_start(&drive);
    CHECK(!is_there(&drive, SWAP_NEW_PATH) && !swap_is_on());
    uint8_t* large = calloc(1, SWAP_LEAST_SIZE);
    CHECK(fat_write_whole(&drive.volume, SWAP_PATH, large, SWAP_LEAST_SIZE) == FAT_OK);
    free(large);
    swap_start(&drive);
    CHECK(!swap_is_on() && pieces_in_use == before);

    // not on USB
    memcpy(drive.name, "usb0", 5);
    CHECK(swap_change(SIZE, NULL) == SWAP_BAD_DRIVE && swap_most_size() == 0);
}

int main() {
    contents = malloc((size_t) DISK_SECTORS * SECTOR_SIZE);
    CHECK(swap_read_size("64M") == 64ull << 20 && swap_read_size("2g") == 2ull << 30 && swap_read_size("2") == 0);
    CHECK(swap_read_size("") == 0 && swap_read_size("M") == 0 && swap_read_size("2GB") == 0 && swap_read_size("-1G") == 0);
    CHECK(swap_read_size("99999999999999999999G") == 0);
    CHECK(swap_change(SIZE, NULL) == SWAP_IS_PORTABLE);
    test_drive(false);
    test_drive(true);
    printf("All swap tests passed\n");
    return 0;
}
