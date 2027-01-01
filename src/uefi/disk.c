#include "disk.h"
#include "string.h"

// Asking UEFI for each sector is slow, so always read more, and keep it.
#define CACHE_SIZE 65536

static struct BlockIo* io;
static uint8_t cache[CACHE_SIZE] __attribute__((aligned(4096)));
static uint64_t cache_start; // in sectors
static uint32_t cache_sectors = 0;

// Blocks are 2048 bytes on a CD, and 4096 on some disks.
static uint32_t sectors_per_block() {
    return io->media->block_size / SECTOR_SIZE;
}

static bool fill_cache(uint64_t sector) {
    uint64_t block = sector / sectors_per_block();
    uint64_t count = CACHE_SIZE / io->media->block_size;

    if (block > io->media->last_block) {
        return false;
    }
    if (count > io->media->last_block - block + 1) {
        count = io->media->last_block - block + 1;
    }
    cache_sectors = 0;
    if (io->read(io, io->media->id, block, count * io->media->block_size, cache) != 0) {
        return false;
    }
    cache_start = block * sectors_per_block();
    cache_sectors = count * sectors_per_block();
    return true;
}

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device;
    if ((sector < cache_start || sector - cache_start >= cache_sectors) && !fill_cache(sector)) {
        return false;
    }
    memcpy(data, cache + (sector - cache_start) * SECTOR_SIZE, SECTOR_SIZE);
    return true;
}

static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    if (io->media->is_read_only || !fill_cache(sector)) {
        return false;
    }

    // a whole block, which may have more sectors than this one
    memcpy(cache + (sector - cache_start) * SECTOR_SIZE, data, SECTOR_SIZE);
    bool is_written = io->write(io, io->media->id, sector / sectors_per_block(), io->media->block_size, cache) == 0;
    cache_sectors = 0; // read it again, to see what is really there
    return is_written;
}

static bool disk_flush(struct BlockDevice* device) {
    (void) device;
    return io->flush(io) == 0;
}

bool disk_open(struct BootServices* boot, Handle image, struct FatVolume* volume) {
    static const struct Guid image_guid = GUID_LOADED_IMAGE;
    static const struct Guid io_guid = GUID_BLOCK_IO;
    static struct BlockDevice device;
    struct LoadedImage* loaded;

    if (boot->handle_protocol(image, &image_guid, (void**) &loaded) != 0
        || boot->handle_protocol(loaded->device, &io_guid, (void**) &io) != 0
        || io->media->block_size < SECTOR_SIZE || io->media->block_size > 4096 || io->media->block_size % SECTOR_SIZE != 0) {
        return false;
    }

    device.num_sectors = (io->media->last_block + 1) * sectors_per_block();
    device.read = disk_read;
    device.write = disk_write;
    device.flush = disk_flush;
    return fat_mount(volume, &device, 0, device.num_sectors);
}
