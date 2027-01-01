#include "partitions.h"
#include "string.h"

#define OLD_TABLE 446
#define OLD_ENTRY_SIZE 16
#define TYPE_NEW_TABLE 0xEE // the disk has the new kind, and this only protects it

#define NEW_TABLE_SECTOR 1
#define MOST_ENTRIES 128

typedef void (*AddPartition)(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors);

static uint32_t get32(const uint8_t* data) {
    return data[0] | data[1] << 8 | data[2] << 16 | (uint32_t) data[3] << 24;
}

static uint64_t get64(const uint8_t* data) {
    return get32(data) | (uint64_t) get32(data + 4) << 32;
}

// Normal files from Windows or a flash drive, what UEFI starts from, and those of Linux
static bool is_new_type_known(const uint8_t type[16]) {
    static const uint8_t normal[16] = { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 };
    static const uint8_t uefi[16] = { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B };

    static const uint8_t linux_files[16] = { 0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 };
    static const uint8_t linux_root[16] = { 0xE3, 0xBC, 0x68, 0x4F, 0xCD, 0xE8, 0xB1, 0x4D, 0x96, 0xE7, 0xFB, 0xCA, 0xF9, 0x84, 0xB7, 0x09 };
    static const uint8_t linux_home[16] = { 0xE1, 0xC7, 0x3A, 0x93, 0xB4, 0x2E, 0x13, 0x4F, 0xB8, 0x44, 0x0E, 0x14, 0xE2, 0xAE, 0xF9, 0x15 };
    static const uint8_t* const known[] = { normal, uefi, linux_files, linux_root, linux_home };

    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        if (memcmp(type, known[i], 16) == 0) {
            return true;
        }
    }
    return false;
}

// Returns false if there is no table at this sector.
static bool find_new(struct BlockDevice* disk, uint64_t table, AddPartition add) {
    uint8_t data[SECTOR_SIZE];

    if (!disk->read(disk, table, data) || memcmp(data, "EFI PART", 8) != 0) {
        return false;
    }

    uint64_t entries = get64(data + 72);
    uint32_t count = get32(data + 80);
    uint32_t size = get32(data + 84);
    if (size < 128 || size > SECTOR_SIZE || (size & (size - 1)) != 0 || entries >= disk->num_sectors) {
        return false;
    }

    uint32_t per_sector = SECTOR_SIZE / size;
    for (uint32_t i = 0; i < count && i < MOST_ENTRIES; i++) {
        const uint8_t* entry = data + i % per_sector * size;

        if (i % per_sector == 0 && !disk->read(disk, entries + i / per_sector, data)) {
            return true;
        }
        uint64_t start = get64(entry + 32);
        uint64_t last = get64(entry + 40);
        if (is_new_type_known(entry) && start > 0 && start <= last && last < disk->num_sectors) {
            add(disk, start, last - start + 1);
        }
    }
    return true;
}

static bool is_old_type_known(uint8_t type) {
    // the types used for FAT16, FAT32, exFAT or NTFS, and Linux, and the one that UEFI starts from
    return type == 0xEF || type == 0x83 || type == 0x07 || type == 0x04 || type == 0x06 || type == 0x0B || type == 0x0C || type == 0x0E;
}

void partitions_find(struct BlockDevice* disk, AddPartition add) {
    uint8_t data[SECTOR_SIZE];

    if (!disk->read(disk, 0, data) || data[510] != 0x55 || data[511] != 0xAA) {
        return;
    }

    for (int i = 0; i < 4; i++) {
        const uint8_t* entry = data + OLD_TABLE + i * OLD_ENTRY_SIZE;

        if (entry[4] == TYPE_NEW_TABLE) {
            // there is a copy at the end, in case the first one is damaged
            if (!find_new(disk, NEW_TABLE_SECTOR, add)) {
                find_new(disk, disk->num_sectors - 1, add);
            }
            return;
        }
    }

    for (int i = 0; i < 4; i++) {
        const uint8_t* entry = data + OLD_TABLE + i * OLD_ENTRY_SIZE;

        if (is_old_type_known(entry[4])) {
            add(disk, get32(entry + 8), get32(entry + 12));
        }
    }
}
