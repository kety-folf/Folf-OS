#pragma once

#include "folf.h"

// Shows how disks are divided, and changes that. This needs Folf-OS 2.7 or newer.
//
// Folf-OS refuses changes by someone who isn't an admin, to the partition that it runs from,
// and to a drive with open files.

#define DISK_MOST_PARTS 64
#define DISK_SECTOR_SIZE 512

enum DiskTable {
    DISK_NO_TABLE, // one file system without partitions, or nothing that Folf-OS knows
    DISK_MBR,
    DISK_GPT,
};

// The kernel has the same structs (see src/intf/disk_call.h).
struct DiskPart {
    uint64_t start; // sectors
    uint64_t num_sectors;
    uint32_t is_free; // not a partition, but a place for a new one
    uint32_t is_system; // Folf-OS runs from it
    char drive[8]; // like "hd1", or empty if Folf-OS can't read it
    char files[16]; // like "FAT32" or "Linux swap"
};

struct DiskDetails {
    uint32_t id; // another disk never gets the same one
    uint32_t table;
    uint64_t num_sectors;
    char name[48];
    uint32_t is_system;
    uint32_t is_damaged; // the table. Then the disk can only be erased.
    uint32_t room; // for how many more partitions the table has room
    uint32_t num_parts;
    struct DiskPart parts[DISK_MOST_PARTS];
    uint8_t needs_check[DISK_MOST_PARTS]; // 1 for each part that nobody has closed properly
};

enum DiskAction {
    DISK_ERASE, // the whole disk, with a new table
    DISK_ADD, // a new partition, in a free place
    DISK_FORMAT,
    DISK_REMOVE,
    DISK_CHECK, // these three only for disk_check: look for mistakes, without changing anything
    DISK_REPAIR, // and repair them
    DISK_CHECK_LATER, // at the next start. For the partition that Folf-OS runs from.
};

enum DiskFiles {
    DISK_FAT, // FAT16 up to 512 MB, and then FAT32
    DISK_EXFAT,
    DISK_BTRFS, // at least 136 MB, from Folf-OS 3.4 on
};

struct DiskChange {
    uint32_t id;
    uint32_t action;
    uint64_t start; // for all but DISK_ERASE: exactly what the part has, or where the new one goes
    uint64_t num_sectors;
    uint32_t files; // for DISK_ADD and DISK_FORMAT
    uint32_t table; // for DISK_ERASE
};

// The numbers start at 0. False if there are no more, or this Folf-OS is too old.
bool disk_get(int number, struct DiskDetails* details);

// Returns 0 or a problem. Formatting a big disk can take a minute.
int64_t disk_change(const struct DiskChange* change);

// The same as struct DriveReport in src/intf/drive_check.h.
#define DISK_REPORT_NAMES 4
struct DiskReport {
    uint32_t files;
    uint32_t folders;
    uint32_t was_open; // nobody said that it was complete, like after a power cut
    uint32_t mistakes; // that cost nothing
    uint32_t shortened; // files and folders that have lost their end, or everything
    uint32_t removed; // names that lead nowhere
    uint32_t left; // folders that can't be read, and that stay as they are
    uint32_t is_space_kept; // it may belong to something that is damaged, so it isn't freed yet
    uint64_t lost_space; // bytes that count as used, but belong to nothing
    char names[DISK_REPORT_NAMES][64]; // some of what is shortened, removed or left
};

// FAT and exFAT only. Returns 0 if it was checked, whatever was found, or a problem. This needs
// Folf-OS 2.8 or newer.
int64_t disk_check(const struct DiskChange* change, struct DiskReport* report);
