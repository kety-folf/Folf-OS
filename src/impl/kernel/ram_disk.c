#include "ram_disk.h"
#include "string.h"

#define NUM_SECTORS (8 * 1024 * 1024 / SECTOR_SIZE)

static uint8_t memory[NUM_SECTORS][SECTOR_SIZE];

static bool ram_disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    if (sector >= device->num_sectors) {
        return false;
    }

    memcpy(data, memory[sector], SECTOR_SIZE);
    return true;
}

static bool ram_disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    if (sector >= device->num_sectors) {
        return false;
    }

    memcpy(memory[sector], data, SECTOR_SIZE);
    return true;
}

static bool ram_disk_flush(struct BlockDevice* device) {
    (void) device;
    return true;
}

void ram_disk_init(struct BlockDevice* device) {
    *device = (struct BlockDevice) {
        .name = "Memory (lost at shutdown)",
        .num_sectors = NUM_SECTORS,
        .read = ram_disk_read,
        .write = ram_disk_write,
        .flush = ram_disk_flush,
    };
}
