#pragma once

#include "fat.h"

struct Drive {
    char name[8]; // "ram", "hd0", "hd1"... and "usb0" for what can be pulled out
    uint32_t id; // never used again
    struct FatVolume volume;
};

// Make an empty memory drive and find every partition on the disks that we can read. Can be
// called again after a disk was changed.
void drives_init();

// For disks that come and go. What was on one stays in memory, because something may still
// use it, but all of that fails. False if there are too many.
bool drives_add_disk(struct BlockDevice* disk);
void drives_remove_disk(struct BlockDevice* disk);

// The numbers change when something is pulled out, so don't keep them.
int drives_count();
struct Drive* drives_get(int number);

// Find a drive by name. NULL if there isn't one.
struct Drive* drives_find(const char* name);

// Disks, including ones with nothing we can read.
int drives_disk_count();
struct BlockDevice* drives_get_disk(int number);
