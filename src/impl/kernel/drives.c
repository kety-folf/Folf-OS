#include "drives.h"
#include "ahci.h"
#include "ata.h"
#include "disk_cache.h"
#include "nvme.h"
#include "partitions.h"
#include "ram_disk.h"
#include "string.h"

#define MAX_DRIVES 10 // one digit in "hd8"
#define MAX_DISKS DISK_CACHE_DISKS

static struct BlockDevice ram_disk;
static struct BlockDevice real_disks[MAX_DISKS];
static struct BlockDevice disks[MAX_DISKS]; // the same, but faster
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

static void add_partition(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors) {
    add_drive(disk, start, num_sectors);
}

static void find_disks() {
    num_disks = ata_find_disks(real_disks);
    num_disks += ahci_find_disks(real_disks + num_disks, MAX_DISKS - num_disks);
    num_disks += nvme_find_disks(real_disks + num_disks, MAX_DISKS - num_disks);

    for (int i = 0; i < num_disks; i++) {
        if (!disk_cache_init(&disks[i], &real_disks[i])) {
            disks[i] = real_disks[i];
        }
    }
}

void drives_init() {
    static bool is_first = true;

    num_drives = 0;
    ram_disk_init(&ram_disk);
    fat_format(&ram_disk, 0, ram_disk.num_sectors);
    add_drive(&ram_disk, 0, ram_disk.num_sectors);

    if (is_first) {
        find_disks();
        is_first = false;
    }
    for (int i = 0; i < num_disks; i++) {
        // some disks have no partitions, just one file system
        if (!add_drive(&disks[i], 0, disks[i].num_sectors)) {
            partitions_find(&disks[i], add_partition);
        }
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
