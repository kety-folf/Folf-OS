#pragma once

#include "block.h"

// What an IDE or SATA disk says about itself: its size, name and sectors. False if it
// is a kind that we can't use. Doesn't set the functions of the disk.
bool disk_info_read(const uint16_t info[SECTOR_SIZE / 2], struct BlockDevice* disk);

// Can it use sector numbers of 48 bits? Only very old disks can't.
bool disk_info_is_48_bit(const uint16_t info[SECTOR_SIZE / 2]);

// Copy a name of up to 40 letters, without the spaces at the end.
void disk_info_set_name(struct BlockDevice* disk, const char name[40]);
