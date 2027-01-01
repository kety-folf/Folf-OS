#pragma once

#include "block.h"

// Find the parts of a disk that can have files that we can read. Calls add for each one.
// Knows both ways to divide a disk: the old one (MBR), and the one of newer computers
// (GPT).
void partitions_find(struct BlockDevice* disk, void (*add)(struct BlockDevice* disk, uint64_t start, uint64_t num_sectors));
