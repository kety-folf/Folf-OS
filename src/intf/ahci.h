#pragma once

#include "block.h"

// Look for SATA disks. Returns how many were found, at most most_disks. CD drives are
// skipped. Call this only once.
int ahci_find_disks(struct BlockDevice* disks, int most_disks);
