#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SECTOR_SIZE 512
#define BLOCK_MOST_SECTORS 128

// Anything that stores numbered 512-byte sectors: a disk or a block of memory.
struct BlockDevice {
    char name[41];
    uint64_t num_sectors;
    uint32_t id; // for the driver's own use

    // These return false if the device reports an error.
    bool (*read)(struct BlockDevice* device, uint64_t sector, void* data);
    bool (*write)(struct BlockDevice* device, uint64_t sector, const void* data);
    bool (*flush)(struct BlockDevice* device); // finish any delayed writes

    // Read several sectors at once, which is faster, but not more than
    // BLOCK_MOST_SECTORS. NULL if the device can't.
    bool (*read_many)(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data);
    bool (*write_many)(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data); // the same
};
