#include "disk_cache.h"
#include "memory.h"
#include "pages.h"
#include "string.h"
#include "user_memory.h"

#include <stdbool.h>
#include <stddef.h>

#define SECTORS_PER_PAGE (PAGE_SIZE / SECTOR_SIZE)
#define NUM_SLOTS 8192 // 32 MB
#define MEMORY_PART 4 // leave at least this part of the memory free: a quarter

// Each page of a disk has only one slot where it can be. The newest one stays.
struct Slot {
    uint8_t* data; // NULL until it is used
    uint64_t page;
    uint8_t disk;
    uint8_t known; // a bit for each sector
};

static struct Slot* slots = NULL;
static struct BlockDevice* real_disks[DISK_CACHE_DISKS]; // NULL for none

static struct Slot* find_slot(uint32_t disk, uint64_t sector) {
    uint64_t page = sector / SECTORS_PER_PAGE;

    // disks start with the same things, so don't put those in the same slots
    return &slots[(page + disk * (NUM_SLOTS / DISK_CACHE_DISKS)) % NUM_SLOTS];
}

static bool is_known(const struct Slot* slot, uint32_t disk, uint64_t sector) {
    return slot->disk == disk && slot->page == sector / SECTORS_PER_PAGE && (slot->known & 1 << sector % SECTORS_PER_PAGE);
}

static void remember(uint32_t disk, uint64_t sector, const uint8_t* data) {
    struct Slot* slot = find_slot(disk, sector);

    if (slot->data == NULL) {
        slot->data = pages_available_for_kernel() > pages_total() / MEMORY_PART ? pages_alloc(1) : NULL;
        if (slot->data == NULL) {
            return;
        }
    }
    if (slot->disk != disk || slot->page != sector / SECTORS_PER_PAGE) {
        slot->disk = disk;
        slot->page = sector / SECTORS_PER_PAGE;
        slot->known = 0;
    }
    memcpy(slot->data + sector % SECTORS_PER_PAGE * SECTOR_SIZE, data, SECTOR_SIZE);
    slot->known |= 1 << sector % SECTORS_PER_PAGE;
}

static bool read_disk(struct BlockDevice* real, uint64_t sector, uint32_t count, uint8_t* data) {
    if (count > 1 && real->read_many != NULL) {
        return real->read_many(real, sector, count, data);
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!real->read(real, sector + i, data + i * SECTOR_SIZE)) {
            return false;
        }
    }
    return true;
}

// Memory of a program must be there and stay there meanwhile. Bringing it back from the swap file
// would use the same disk in the middle of this.
static bool read_real(struct BlockDevice* real, uint64_t sector, uint32_t count, uint8_t* data) {
    bool is_read = user_memory_hold((uint64_t) data, (uint64_t) count * SECTOR_SIZE, true) && read_disk(real, sector, count, data);

    user_memory_let_go();
    return is_read;
}

static bool cache_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    uint8_t* to = data;
    uint32_t done = 0;

    while (done < count) {
        struct Slot* slot = find_slot(device->id, sector + done);

        if (is_known(slot, device->id, sector + done)) {
            memcpy(to + done * SECTOR_SIZE, slot->data + (sector + done) % SECTORS_PER_PAGE * SECTOR_SIZE, SECTOR_SIZE);
            done++;
            continue;
        }

        // read everything that is missing here in one go
        uint32_t missing = 1;
        while (done + missing < count && !is_known(find_slot(device->id, sector + done + missing), device->id, sector + done + missing)) {
            missing++;
        }
        if (!read_real(real_disks[device->id], sector + done, missing, to + done * SECTOR_SIZE)) {
            return false;
        }
        for (uint32_t i = 0; i < missing; i++) {
            remember(device->id, sector + done + i, to + (done + i) * SECTOR_SIZE);
        }
        done += missing;
    }

    return true;
}

static bool cache_read(struct BlockDevice* device, uint64_t sector, void* data) {
    return cache_read_many(device, sector, 1, data);
}

static bool write_disk(struct BlockDevice* real, uint64_t sector, uint32_t count, const uint8_t* data) {
    if (count > 1 && real->write_many != NULL) {
        return real->write_many(real, sector, count, data);
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!real->write(real, sector + i, data + i * SECTOR_SIZE)) {
            return false;
        }
    }
    return true;
}

static bool write_real(struct BlockDevice* real, uint64_t sector, uint32_t count, const uint8_t* data) {
    bool is_written = user_memory_hold((uint64_t) data, (uint64_t) count * SECTOR_SIZE, false) && write_disk(real, sector, count, data);

    user_memory_let_go();
    return is_written;
}

static bool cache_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    bool is_written = write_real(real_disks[device->id], sector, count, data);

    for (uint32_t i = 0; i < count; i++) {
        struct Slot* slot = find_slot(device->id, sector + i);

        if (is_written) {
            remember(device->id, sector + i, (const uint8_t*) data + i * SECTOR_SIZE);
        } else if (is_known(slot, device->id, sector + i)) {
            slot->known &= ~(1 << (sector + i) % SECTORS_PER_PAGE); // nobody knows what is there now
        }
    }
    return is_written;
}

static bool cache_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    return cache_write_many(device, sector, 1, data);
}

static bool cache_flush(struct BlockDevice* device) {
    return real_disks[device->id]->flush(real_disks[device->id]);
}

bool disk_cache_init(struct BlockDevice* cached, struct BlockDevice* real) {
    if (slots == NULL) {
        slots = memory_alloc(NUM_SLOTS * sizeof(*slots));
    }
    uint32_t number = 0;
    while (number < DISK_CACHE_DISKS && real_disks[number] != NULL) {
        number++;
    }
    if (slots == NULL || number == DISK_CACHE_DISKS) {
        return false;
    }

    *cached = *real;
    cached->id = number;
    cached->read = cache_read;
    cached->read_many = cache_read_many;
    cached->write = cache_write;
    cached->write_many = cache_write_many;
    cached->flush = cache_flush;
    real_disks[number] = real;
    return true;
}

struct BlockDevice* disk_cache_real(const struct BlockDevice* cached) {
    return cached->read == cache_read ? real_disks[cached->id] : NULL;
}

static bool fail_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device, (void) sector, (void) data;
    return false;
}

static bool fail_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    (void) device, (void) sector, (void) count, (void) data;
    return false;
}

static bool fail_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device, (void) sector, (void) data;
    return false;
}

static bool fail_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    (void) device, (void) sector, (void) count, (void) data;
    return false;
}

static bool fail_flush(struct BlockDevice* device) {
    (void) device;
    return false;
}

void disk_cache_remove(struct BlockDevice* cached) {
    // another disk can get the same number
    for (int i = 0; i < NUM_SLOTS; i++) {
        if (slots[i].disk == cached->id) {
            slots[i].known = 0;
        }
    }
    real_disks[cached->id] = NULL;
    disk_cache_break(cached);
}

void disk_cache_break(struct BlockDevice* device) {
    device->read = fail_read;
    device->read_many = fail_read_many;
    device->write = fail_write;
    device->write_many = fail_write_many;
    device->flush = fail_flush;
}
