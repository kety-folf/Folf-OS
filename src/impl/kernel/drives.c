#include "drives.h"
#include "ata.h"
#include "disk_cache.h"
#include "ram_disk.h"
#include "string.h"

#define MAX_DRIVES 10 // one digit in "hd8"
#define PARTITION_TABLE 446
#define PARTITION_ENTRY_SIZE 16

static struct BlockDevice ram_disk;
static struct BlockDevice real_disks[ATA_MAX_DISKS];
static struct BlockDevice disks[ATA_MAX_DISKS]; // the same, but faster
static int num_disks = 0;

static struct Drive drives[MAX_DRIVES];
static int num_drives = 0;

static bool add_drive(struct BlockDevice* device, uint64_t start, uint64_t num_sectors) {
    if (num_drives == MAX_DRIVES) {
        return false;
    }

    struct Drive* drive = &drives[num_drives];
    if (!fat_mount(&drive->volume, device, start, num_sectors)) {
        return false;
    }

    if (device == &ram_disk) {
        memcpy(drive->name, "ram", 4);
    } else {
        memcpy(drive->name, "hd0", 4);
        drive->name[2] = '0' + num_drives - 1; // the first drive is always ram
    }

    num_drives++;
    return true;
}

static uint32_t get32(const uint8_t* data) {
    return data[0] | data[1] << 8 | data[2] << 16 | (uint32_t) data[3] << 24;
}

static void find_partitions(struct BlockDevice* disk) {
    uint8_t data[SECTOR_SIZE];

    // some disks have no partitions, just one file system
    if (add_drive(disk, 0, disk->num_sectors)) {
        return;
    }

    if (!disk->read(disk, 0, data) || data[510] != 0x55 || data[511] != 0xAA) {
        return;
    }

    for (int i = 0; i < 4; i++) {
        uint8_t* entry = data + PARTITION_TABLE + i * PARTITION_ENTRY_SIZE;
        uint8_t type = entry[4];

        // the types used for FAT16 and FAT32, and the one that UEFI starts from
        if (type == 0xEF || type == 0x04 || type == 0x06 || type == 0x0B || type == 0x0C || type == 0x0E) {
            add_drive(disk, get32(entry + 8), get32(entry + 12));
        }
    }
}

void drives_init() {
    num_drives = 0;
    ram_disk_init(&ram_disk);
    fat_format(&ram_disk, 0, ram_disk.num_sectors);
    add_drive(&ram_disk, 0, ram_disk.num_sectors);

    num_disks = ata_find_disks(real_disks);
    for (int i = 0; i < num_disks; i++) {
        if (!disk_cache_init(&disks[i], &real_disks[i])) {
            disks[i] = real_disks[i];
        }
        find_partitions(&disks[i]);
    }
}

int drives_count() {
    return num_drives;
}

struct Drive* drives_get(int number) {
    return &drives[number];
}

struct Drive* drives_find(const char* name) {
    for (int i = 0; i < num_drives; i++) {
        if (same_name(drives[i].name, name)) {
            return &drives[i];
        }
    }

    return NULL;
}

int drives_disk_count() {
    return num_disks;
}

struct BlockDevice* drives_get_disk(int number) {
    return &disks[number];
}
