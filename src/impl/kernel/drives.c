#include "drives.h"
#include "ahci.h"
#include "ata.h"
#include "disk_cache.h"
#include "memory.h"
#include "nvme.h"
#include "other_files.h"
#include "partitions.h"
#include "ram_disk.h"
#include "string.h"

#define MAX_DRIVES 21 // the ram drive, and one digit in "hd9" and "usb9"
#define MAX_DISKS DISK_CACHE_DISKS

static struct BlockDevice ram_disk;
static struct BlockDevice real_disks[MAX_DISKS];
static struct BlockDevice own_disks[MAX_DISKS]; // the same, but faster
static int num_own_disks = 0;

// Everything, also what was plugged in
static struct BlockDevice* disks[MAX_DISKS];
static struct BlockDevice* disks_behind[MAX_DISKS]; // the real ones
static uint32_t disk_ids[MAX_DISKS];
static uint32_t next_disk_id = 1;
static int num_disks = 0;
static struct Drive* drives[MAX_DRIVES];
static int num_drives = 0;
static struct Drive* hidden = NULL;

// Drives that were removed use this, because something may still know them
static struct BlockDevice broken;

static bool is_own(const struct BlockDevice* device) {
    return device >= own_disks && device < own_disks + MAX_DISKS;
}

// Make a drive with a name that is free. NULL if there are too many.
static struct Drive* new_drive(const struct BlockDevice* device) {
    char name[8] = "ram";

    if (device != &ram_disk) {
        memcpy(name, is_own(device) ? "hd0\0" : "usb0", 5);
        char* digit = &name[is_own(device) ? 2 : 3];

        while (drives_find(name) != NULL) {
            if ((*digit)++ == '9') {
                return NULL;
            }
        }
    }

    struct Drive* drive = memory_alloc(sizeof(*drive));
    if (drive != NULL) {
        memcpy(drive->name, name, sizeof(name));
    }
    return drive;
}

typedef bool (*Mount)(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors);

static bool add_drive(struct BlockDevice* device, uint64_t start, uint64_t num_sectors, Mount mount) {
    static uint32_t next_id = 0;
    struct Drive* drive = new_drive(device);

    if (drive == NULL) {
        return false;
    }
    if (!mount(&drive->volume, device, start, num_sectors)) {
        memory_free(drive);
        return false;
    }

    drive->start = start;
    drive->num_sectors = num_sectors;
    drive->id = next_id++;
    drives[num_drives++] = drive;
    return true;
}

bool drives_add_part(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors) {
    return add_drive(disk, start, num_sectors, fat_mount) || add_drive(disk, start, num_sectors, other_mount);
}

static void add_partition(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors) {
    drives_add_part(disk, start, num_sectors);
}

// Add everything on a disk that we can read.
static void add_drives(struct BlockDevice* disk) {
    // some disks have no partitions, just one file system
    if (add_drive(disk, 0, disk->num_sectors, fat_mount)) {
        return;
    }
    int before = num_drives;
    partitions_find(disk, add_partition);

    // Making partitions can leave an older file system in the space before them, so first look
    // for those.
    if (num_drives == before) {
        add_drive(disk, 0, disk->num_sectors, other_mount);
    }
}

static void find_disks() {
    num_own_disks = ata_find_disks(real_disks);
    num_own_disks += ahci_find_disks(real_disks + num_own_disks, MAX_DISKS - num_own_disks);
    num_own_disks += nvme_find_disks(real_disks + num_own_disks, MAX_DISKS - num_own_disks);

    for (int i = 0; i < num_own_disks; i++) {
        if (!disk_cache_init(&own_disks[i], &real_disks[i])) {
            own_disks[i] = real_disks[i];
        }
        disks_behind[num_disks] = &real_disks[i];
        disk_ids[num_disks] = next_disk_id++;
        disks[num_disks++] = &own_disks[i];
    }
}

void drives_init() {
    static bool is_first = true;

    // nothing uses them now
    for (int i = 0; i < num_drives; i++) {
        if (drives[i]->volume.other != NULL) {
            fat_set_clean(&drives[i]->volume);
        }
        other_unmount(&drives[i]->volume);
        memory_free(drives[i]);
    }
    num_drives = 0;
    ram_disk_init(&ram_disk);
    fat_format(&ram_disk, 0, ram_disk.num_sectors);
    add_drive(&ram_disk, 0, ram_disk.num_sectors, fat_mount);

    if (is_first) {
        find_disks();
        is_first = false;
    }
    for (int i = 0; i < num_disks; i++) {
        add_drives(disks[i]);
    }
}

bool drives_add_disk(struct BlockDevice* real) {
    struct BlockDevice* disk = num_disks < MAX_DISKS ? memory_alloc(sizeof(*disk)) : NULL;

    if (disk == NULL || !disk_cache_init(disk, real)) {
        memory_free(disk);
        return false;
    }
    disks_behind[num_disks] = real;
    disk_ids[num_disks] = next_disk_id++;
    disks[num_disks++] = disk;
    add_drives(disk);
    return true;
}

void drives_remove_disk(struct BlockDevice* real) {
    int number = 0;
    int kept = 0;

    while (number < num_disks && disks_behind[number] != real) {
        number++;
    }
    if (number == num_disks) {
        return;
    }

    struct BlockDevice* disk = disks[number];
    disk_cache_remove(disk);
    for (int i = 0; i < num_drives; i++) {
        if (drives[i]->volume.device != disk) {
            drives[kept++] = drives[i];
        }
    }
    num_drives = kept;
    num_disks--;
    for (int i = number; i < num_disks; i++) {
        disks[i] = disks[i + 1];
        disks_behind[i] = disks_behind[i + 1];
        disk_ids[i] = disk_ids[i + 1];
    }
}

// Returns false if it isn't there.
static bool take_out(const struct Drive* drive) {
    int number = 0;

    while (number < num_drives && drives[number] != drive) {
        number++;
    }
    if (number == num_drives) {
        return false;
    }
    num_drives--;
    for (int i = number; i < num_drives; i++) {
        drives[i] = drives[i + 1];
    }
    return true;
}

void drives_remove(struct Drive* drive) {
    if (!take_out(drive)) {
        return;
    }

    if (drive->volume.other != NULL) {
        fat_set_clean(&drive->volume); // what it still has in memory
    }
    if (broken.read == NULL) {
        disk_cache_break(&broken);
    }
    drive->volume.device = &broken;
}

void drives_hide(struct Drive* drive) {
    size_t letters = strlen(drive->name) - 1; // and one digit

    if (!take_out(drive)) {
        return;
    }
    for (int i = 0; i < num_drives; i++) {
        char* name = drives[i]->name;

        if (strlen(name) == letters + 1 && memcmp(name, drive->name, letters) == 0 && name[letters] > drive->name[letters]) {
            name[letters]--;
        }
    }
    memcpy(drive->name, "boot", 5);
    hidden = drive;
}

struct Drive* drives_get_hidden() {
    return hidden;
}

int drives_count() {
    return num_drives;
}

struct Drive* drives_get(int number) {
    return drives[number];
}

struct Drive* drives_find(const char* name) {
    for (int i = 0; i < num_drives; i++) {
        if (same_name(drives[i]->name, name)) {
            return drives[i];
        }
    }

    return NULL;
}

int drives_disk_count() {
    return num_disks;
}

struct BlockDevice* drives_get_disk(int number) {
    return disks[number];
}

uint32_t drives_get_disk_id(int number) {
    return disk_ids[number];
}
