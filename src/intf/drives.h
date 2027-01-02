#pragma once

#include "fat.h"

struct Drive {
    char name[8]; // "ram", "hd0", "hd1"... and "usb0" for what can be pulled out
    uint32_t id; // never used again
    uint64_t start; // the sectors of the disk that it has
    uint64_t num_sectors;
    struct FatVolume volume;
};

// Make an empty memory drive and find every partition on the disks that we can read. Can be
// called again after a disk was changed.
void drives_init();

// For disks that come and go. What was on one stays in memory, because something may still
// use it, but all of that fails. False if there are too many.
bool drives_add_disk(struct BlockDevice* disk);
void drives_remove_disk(struct BlockDevice* disk);

// The same for a part of a disk, when that is changed. A drive that is removed must not have
// open files. Add returns false if there is nothing that we can read.
void drives_remove(struct Drive* drive);
bool drives_add_part(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors);

// Take a drive out of the list, so that no path leads to it. Those after it on the same kind of
// disk move up, so only do this before anyone has used a name. There can be one, and the
// Disks program shows it.
void drives_hide(struct Drive* drive);
struct Drive* drives_get_hidden(); // or NULL

// The numbers change when something is pulled out, so don't keep them.
int drives_count();
struct Drive* drives_get(int number);

// Find a drive by name. NULL if there isn't one.
struct Drive* drives_find(const char* name);

// Disks, including ones with nothing we can read.
int drives_disk_count();
struct BlockDevice* drives_get_disk(int number);
uint32_t drives_get_disk_id(int number); // stays the same, and is never used again
