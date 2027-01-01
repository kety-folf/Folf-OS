#pragma once

#include "block.h"

// Look for NVMe disks. Returns how many were found, at most most_disks. Call this only
// once.
int nvme_find_disks(struct BlockDevice* disks, int most_disks);
