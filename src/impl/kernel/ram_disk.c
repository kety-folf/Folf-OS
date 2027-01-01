#include "ram_disk.h"
#include "crash.h"
#include "memory.h"
#include "string.h"

#define NUM_SECTORS (8 * 1024 * 1024 / SECTOR_SIZE)

static uint8_t (*memory)[SECTOR_SIZE] = NULL;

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
    // this can be called again, to start over with an empty drive
    if (memory == NULL) {
        memory = memory_alloc(NUM_SECTORS * SECTOR_SIZE);
    }
    if (memory == NULL) {
        crash("Not enough memory. Folf-OS needs at least 16 MB");
    }

    *device = (struct BlockDevice) {
        .name = "Memory (lost at shutdown)",
        .num_sectors = NUM_SECTORS,
        .read = ram_disk_read,
        .write = ram_disk_write,
        .flush = ram_disk_flush,
    };
}
