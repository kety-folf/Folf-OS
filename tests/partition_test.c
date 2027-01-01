// Tests for how disks are divided, and what they say about themselves. Runs on the build
// machine: make test
#include "disk_info.h"
#include "partitions.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define NUM_SECTORS 4096
static uint8_t contents[NUM_SECTORS][SECTOR_SIZE];
static uint64_t broken_sector = UINT64_MAX;
static uint64_t found[200][2];
static int num_found;

static bool read_one(struct BlockDevice* device, uint64_t sector, void* data) {
    if (sector >= device->num_sectors) return false;
    if (sector == broken_sector) return false;
    memcpy(data, contents[sector], SECTOR_SIZE);
    return true;
}

static struct BlockDevice disk = { .num_sectors = NUM_SECTORS, .read = read_one };

static void add(struct BlockDevice* device, uint64_t start, uint64_t num_sectors) {
    CHECK(device == &disk && num_found < 200);
    found[num_found][0] = start;
    found[num_found++][1] = num_sectors;
}

static int find() {
    num_found = 0;
    partitions_find(&disk, add);
    return num_found;
}

static void put(void* to, uint64_t value, int size) { memcpy(to, &value, size); }

static void old_entry(int number, uint8_t type, uint32_t start, uint32_t count) {
    uint8_t* entry = contents[0] + 446 + number * 16;
    entry[4] = type;
    put(entry + 8, start, 4);
    put(entry + 12, count, 4);
    contents[0][510] = 0x55;
    contents[0][511] = 0xAA;
}

static const uint8_t normal[16] = "\xA2\xA0\xD0\xEB\xE5\xB9\x33\x44\x87\xC0\x68\xB6\xB7\x26\x99\xC7";
static const uint8_t uefi[16] = "\x28\x73\x2A\xC1\x1F\xF8\xD2\x11\xBA\x4B\x00\xA0\xC9\x3E\xC9\x3B";
static const uint8_t linux_type[16] = "\xAF\x3D\xC6\x0F\x83\x84\x72\x47\x8E\x79\x3D\x69\xD8\x47\x7D\xE4";

static void new_table(uint64_t sector, uint64_t entries, uint32_t count, uint32_t size) {
    memcpy(contents[sector], "EFI PART", 8);
    put(contents[sector] + 72, entries, 8);
    put(contents[sector] + 80, count, 4);
    put(contents[sector] + 84, size, 4);
}

static void new_entry(uint64_t entries, int number, int size, const uint8_t type[16], uint64_t start, uint64_t last) {
    uint8_t* entry = contents[entries] + number * size;
    memcpy(entry, type, 16);
    put(entry + 32, start, 8);
    put(entry + 40, last, 8);
}

int main() {
    // nothing, and the old kind
    CHECK(find() == 0);
    old_entry(0, 0x0C, 63, 1000);
    old_entry(1, 0x83, 1063, 1000); // Linux
    old_entry(3, 0xEF, 3000, 500);
    CHECK(find() == 3 && found[0][0] == 63 && found[0][1] == 1000 && found[1][0] == 1063 && found[1][1] == 1000);
    CHECK(found[2][0] == 3000 && found[2][1] == 500);
    contents[0][446 + 16 + 4] = 0x82; // swap space of Linux
    CHECK(find() == 2);
    contents[0][510] = 0;
    CHECK(find() == 0);

    // the new kind, for both sizes of entries
    for (int size = 128; size <= 512; size *= 2) {
        memset(contents, 0, sizeof(contents));
        old_entry(0, 0xEE, 1, UINT32_MAX);
        old_entry(1, 0x0C, 63, 1000); // doesn't count
        new_table(1, 2, 128, size);
        new_entry(2, 0, size, uefi, 200, 299);
        new_entry(2, 1, size, linux_type, 300, 399);
        new_entry(2, 5, size, normal, 400, 400);
        new_entry(2, 6, size, normal, 500, 499); // these are wrong
        new_entry(2, 7, size, normal, 500, NUM_SECTORS);
        new_entry(2, 8, size, normal, 0, 5);
        new_entry(2, 127, size, normal, 1000, NUM_SECTORS - 1);
        CHECK(find() == 4 && found[0][0] == 200 && found[0][1] == 100 && found[1][0] == 300 && found[1][1] == 100);
        CHECK(found[2][0] == 400 && found[2][1] == 1);
        CHECK(found[3][0] == 1000 && found[3][1] == NUM_SECTORS - 1000);
    }

    // a damaged one, with a copy at the end
    new_table(NUM_SECTORS - 1, 2, 6, 512);
    broken_sector = 1;
    CHECK(find() == 3);
    broken_sector = UINT64_MAX;
    contents[1][0] = 'X';
    CHECK(find() == 3);
    broken_sector = 7; // halfway through the list
    CHECK(find() == 2);
    broken_sector = UINT64_MAX;
    uint32_t wrong_sizes[] = { 0, 1, 64, 129, 384, 1024, UINT32_MAX };
    for (int i = 0; i < 7; i++) {
        new_table(NUM_SECTORS - 1, 2, 6, wrong_sizes[i]);
        CHECK(find() == 0);
    }
    new_table(NUM_SECTORS - 1, UINT64_MAX, 6, 128);
    CHECK(find() == 0);

    // anything at all must not crash, or give something outside the disk
    srand(1);
    for (int i = 0; i < 20000; i++) {
        for (int j = 0; j < 4; j++) for (int k = 0; k < 512; k++) contents[j][k] = rand() % 4 ? 0 : rand();
        old_entry(rand() % 4, 0xEE, 1, 1);
        new_table(1, rand() % 8 ? 2 : NUM_SECTORS - 1, rand(), 128);
        for (int j = 0; j < 8; j++) memcpy(contents[2 + j / 4] + j % 4 * 128, rand() % 2 ? normal : uefi, 16);
        for (int j = 0; j < find(); j++) {
            CHECK(found[j][0] > 0 && found[j][1] > 0 && found[j][0] + found[j][1] <= NUM_SECTORS);
        }
    }

    // what disks say
    uint16_t info[256] = { [49] = 1 << 9, [60] = 0x5678, [61] = 0x1234 };
    struct BlockDevice device;
    const char name[] = "AB cd 12                                ";
    for (int i = 0; i < 20; i++) info[27 + i] = name[i * 2] << 8 | name[i * 2 + 1];
    CHECK(disk_info_read(info, &device) && device.num_sectors == 0x12345678 && strcmp(device.name, "AB cd 12") == 0 && !disk_info_is_48_bit(info));
    info[83] = 0x4400;
    info[100] = 1; info[102] = 2;
    CHECK(disk_info_is_48_bit(info) && disk_info_read(info, &device) && device.num_sectors == 0x200000001);
    info[106] = 0x5000; // sectors of 4096 bytes
    CHECK(!disk_info_read(info, &device));
    info[106] = 0x6003; // the disk has those inside, but shows small ones
    CHECK(disk_info_read(info, &device));
    memset(info, 0, sizeof(info));
    CHECK(!disk_info_read(info, &device) && device.name[0] == '\0');

    printf("partitions: all tests passed\n");
    return 0;
}
