#pragma once

#include "block.h"

// Make an empty drive in memory. Its files are lost at shutdown.
void ram_disk_init(struct BlockDevice* device);
