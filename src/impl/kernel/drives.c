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

#define MAX_OWN_DRIVES 10 // one digit in "hd8"
#define MAX_USB_DRIVES 10
#define MAX_DISKS DISK_CACHE_DISKS

static struct BlockDevice ram_disk;
static struct BlockDevice real_disks[MAX_DISKS];
static struct BlockDevice own_disks[MAX_DISKS]; // the same, but faster
static int num_own_disks = 0;
static struct Drive own_drives[MAX_OWN_DRIVES];
static int num_own_drives = 0;

// Everything, also what was plugged in. Those are never given back (see drives.h).
static struct BlockDevice* disks[MAX_DISKS];
static struct BlockDevice* disks_behind[MAX_DISKS]; // the real ones
static int num_disks = 0;
static struct Drive* drives[MAX_OWN_DRIVES + MAX_USB_DRIVES];
static int num_drives = 0;

static bool is_own(const struct BlockDevice* device) {
    return device == &ram_disk || (device >= own_disks && device < own_disks + MAX_DISKS);
}

// Find a place for a drive, and a name that is free. NULL if there are too many.
static struct Drive* new_drive(const struct BlockDevice* device) {
    char name[8] = "usb0";

    if (is_own(device)) {
        return num_own_drives < MAX_OWN_DRIVES ? &own_drives[num_own_drives] : NULL;
    }
    while (drives_find(name) != NULL) {
        if (name[3]++ == '9') {
            return NULL;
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
        if (!is_own(device)) {
            memory_free(drive);
        }
        return false;
    }

    if (device == &ram_disk) {
        memcpy(drive->name, "ram", 4);
    } else if (is_own(device)) {
        memcpy(drive->name, "hd0", 4);
        drive->name[2] = '0' + num_own_drives - 1; // the first drive is always ram
    }
    num_own_drives += is_own(device);
    drive->id = next_id++;
    drives[num_drives++] = drive;
    return true;
}

static void add_partition(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors) {
    if (!add_drive(disk, start, num_sectors, fat_mount)) {
        add_drive(disk, start, num_sectors, other_mount);
    }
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
        disks[num_disks++] = &own_disks[i];
    }
}

void drives_init() {
    static bool is_first = true;

    // nothing uses them now
    for (int i = 0; i < num_drives; i++) {
        other_unmount(&drives[i]->volume);
    }
    for (int i = num_own_drives; i < num_drives; i++) {
        memory_free(drives[i]);
    }
    num_own_drives = 0;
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
    }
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
