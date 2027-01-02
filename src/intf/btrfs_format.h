#pragma once

#include "block.h"

// Makes empty Btrfs drives, which Linux can also use.

#define BTRFS_IDS_SIZE 64 // random numbers. Linux tells drives apart by them.
#define BTRFS_MIN_SECTORS (136 * 2048) // 136 MB

// Everything on it is lost. The date is like the ones of fat.h.
bool btrfs_format(struct BlockDevice* device, uint64_t start, uint64_t num_sectors, const uint8_t ids[BTRFS_IDS_SIZE], uint32_t date);
