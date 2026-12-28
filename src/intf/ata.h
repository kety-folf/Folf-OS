#pragma once

#include "block.h"

#define ATA_MAX_DISKS 4

// Look for IDE hard disks. Returns how many were found. CD drives are skipped.
int ata_find_disks(struct BlockDevice disks[ATA_MAX_DISKS]);
