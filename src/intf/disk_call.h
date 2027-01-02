#pragma once

#include <stdint.h>

// Lets programs see how disks are divided, and change that. All rules are checked here, so no
// program can get around them:
// - only admins can change something, or anyone in portable mode
// - never the partition that Folf-OS runs from, or its whole disk
// - not while a file there is open
//
// Programs have these structs too (see programs/lib/disks.h). New things can only be added at
// the end.

#define DISK_MOST_PARTS 64 // what a program sees, with the free places between them

enum DiskTable {
    DISK_NO_TABLE, // one file system without partitions, or nothing that we know
    DISK_MBR,
    DISK_GPT,
};

struct DiskPart {
    uint64_t start; // sectors of 512 bytes
    uint64_t num_sectors;
    uint32_t is_free; // not a partition, but a place for a new one
    uint32_t is_system; // Folf-OS runs from it
    char drive[8]; // like "hd1", or empty if we can't read it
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
    DISK_CHECK, // these three only for disk_call_check: look for mistakes, without changing anything
    DISK_REPAIR, // and repair them
    DISK_CHECK_LATER, // at the next start. For the partition that Folf-OS runs from.
};

enum DiskFiles {
    DISK_FAT, // FAT16 up to 512 MB, and then FAT32
    DISK_EXFAT,
    DISK_BTRFS, // at least 136 MB
};

struct DiskChange {
    uint32_t id;
    uint32_t action;
    uint64_t start; // for all but DISK_ERASE: exactly what the part has, or where the new one goes
    uint64_t num_sectors;
    uint32_t files; // for DISK_ADD and DISK_FORMAT
    uint32_t table; // for DISK_ERASE
};

// Get a disk, with numbers from 0. Returns 1, 0 if there isn't one, or a problem.
int64_t disk_call_get(uint64_t number, uint64_t address, uint64_t size);

// Returns 0 or a problem. Formatting a big disk can take a minute.
int64_t disk_call_change(uint64_t address, uint64_t size);

// The same rules, for DISK_CHECK and what comes after it. The report is the one in
// drive_check.h.
int64_t disk_call_check(uint64_t change_address, uint64_t report_address, uint64_t report_size);
