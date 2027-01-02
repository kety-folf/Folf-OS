#pragma once

#include "block.h"

// Keeps what was read from disks in memory, because programs and their libraries are
// read again and again. Everything that is written still goes to the disk at once.

#define DISK_CACHE_DISKS 8

// Make a disk that is the same as the real one, but remembers. Every use must go through
// it from then on. False if that isn't possible; then use the real one.
bool disk_cache_init(struct BlockDevice* cached, struct BlockDevice* real);

// The real one, or NULL if this one doesn't remember. It is for what would only waste the memory
// here, and nothing else may use the same sectors meanwhile.
struct BlockDevice* disk_cache_real(const struct BlockDevice* cached);

// The real disk was pulled out. From now on, using the other one always fails.
void disk_cache_remove(struct BlockDevice* cached);

// Make a device that always fails.
void disk_cache_break(struct BlockDevice* device);
