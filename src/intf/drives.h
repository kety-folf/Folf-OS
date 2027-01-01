#pragma once

#include "fat.h"

struct Drive {
    char name[8]; // "ram", "hd0", "hd1"...
    struct FatVolume volume;
};

// Make an empty memory drive and find every FAT partition on the disks. Can be called
// again after a disk was changed.
void drives_init();

int drives_count();
struct Drive* drives_get(int number);

// Find a drive by name. NULL if there isn't one.
struct Drive* drives_find(const char* name);

// Disks, including ones with nothing we can read.
int drives_disk_count();
struct BlockDevice* drives_get_disk(int number);
