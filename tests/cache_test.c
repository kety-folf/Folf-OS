// Tests for keeping what was read from disks. Runs on the build machine: make test
#include "disk_cache.h"
#include "memory.h"
#include "pages.h"
#include "string.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define NUM_SECTORS 200000 // more than is kept
static uint8_t* contents[2];
static uint64_t sectors_read = 0;
static bool is_broken = false;
static uint64_t pages_left = 1000000;

bool user_memory_hold(uint64_t address, uint64_t size, bool can_write) { (void) address; (void) size; (void) can_write; return true; }
void user_memory_let_go() { }
void* memory_alloc(size_t size) { return calloc(1, size); }
void* pages_alloc(size_t count) { CHECK(count == 1 && pages_left > 0); pages_left--; return malloc(PAGE_SIZE); }
uint64_t pages_available_for_kernel() { return pages_left; }
uint64_t pages_total() { return 1000000; }

static bool read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    CHECK(count >= 1 && count <= BLOCK_MOST_SECTORS && sector + count <= NUM_SECTORS);
    sectors_read += count;
    if (is_broken) return false;
    memcpy(data, contents[device->id - 7] + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return true;
}
static bool read_one(struct BlockDevice* device, uint64_t sector, void* data) { return read_many(device, sector, 1, data); }
static bool write_one(struct BlockDevice* device, uint64_t sector, const void* data) {
    // a broken disk may have written half of it
    memcpy(contents[device->id - 7] + sector * SECTOR_SIZE, data, is_broken ? 100 : SECTOR_SIZE);
    return !is_broken;
}
static bool flush(struct BlockDevice* device) { (void) device; return !is_broken; }

int main() {
    static uint8_t data[BLOCK_MOST_SECTORS * SECTOR_SIZE];
    struct BlockDevice real[2], cached[2];

    srand(1);
    for (int i = 0; i < 2; i++) {
        contents[i] = malloc(NUM_SECTORS * SECTOR_SIZE);
        for (int j = 0; j < NUM_SECTORS * SECTOR_SIZE / 4; j++) ((int*) contents[i])[j] = rand();
        real[i] = (struct BlockDevice) { .num_sectors = NUM_SECTORS, .id = i + 7, .read = read_one, .write = write_one, .flush = flush };
        real[i].read_many = i == 0 ? read_many : NULL; // not every disk can
        CHECK(disk_cache_init(&cached[i], &real[i]));
    }

    // the second time comes from memory
    CHECK(cached[0].read_many(&cached[0], 1003, 100, data) && sectors_read == 100);
    CHECK(cached[0].read_many(&cached[0], 1003, 100, data) && cached[0].read(&cached[0], 1050, data) && sectors_read == 100);
    CHECK(cached[0].read_many(&cached[0], 1000, 128, data) && sectors_read == 128);

    for (int i = 0; i < 400000; i++) {
        int disk = rand() % 2;
        // most of it close together, so that there is something to remember
        uint64_t sector = rand() % (rand() % 4 ? 3000 : NUM_SECTORS - BLOCK_MOST_SECTORS);
        uint32_t count = rand() % 8 ? 1 + rand() % 12 : 1 + rand() % BLOCK_MOST_SECTORS;

        is_broken = rand() % 50 == 0;
        if (i == 200000) pages_left = 250010; // then hardly any more
        if (rand() % 3 == 0) {
            for (int j = 0; j < SECTOR_SIZE; j += 4) *(int*) (data + j) = rand();
            CHECK(cached[disk].write(&cached[disk], sector, data) == !is_broken);
            CHECK(cached[disk].flush(&cached[disk]) == !is_broken);
        } else if (cached[disk].read_many(&cached[disk], sector, count, data)) {
            CHECK(memcmp(data, contents[disk] + sector * SECTOR_SIZE, count * SECTOR_SIZE) == 0);
        } else {
            CHECK(is_broken);
        }
    }
    CHECK(pages_left >= 250000);
    // another disk in the same place
    is_broken = false;
    struct BlockDevice next;
    struct BlockDevice old = cached[0];
    CHECK(cached[0].read(&cached[0], 7, data));
    disk_cache_remove(&cached[0]);
    CHECK(!cached[0].read(&cached[0], 7, data) && !cached[0].read_many(&cached[0], 7, 2, data) && !cached[0].write(&cached[0], 7, data) && !cached[0].flush(&cached[0]));
    CHECK(disk_cache_init(&next, &real[0]) && next.id == old.id);
    memset(contents[0] + 7 * SECTOR_SIZE, 5, SECTOR_SIZE);
    CHECK(next.read(&next, 7, data) && data[0] == 5 && cached[1].read(&cached[1], 7, data) && memcmp(data, contents[1] + 7 * SECTOR_SIZE, SECTOR_SIZE) == 0);
    printf("All disk cache tests passed\n");
    return 0;
}
