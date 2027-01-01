#include "ata.h"
#include "port.h"
#include "string.h"

#include <stddef.h>

// Offsets from the channel's first port
#define ATA_DATA 0
#define ATA_COUNT 2
#define ATA_LBA_LOW 3
#define ATA_LBA_MIDDLE 4
#define ATA_LBA_HIGH 5
#define ATA_DRIVE 6
#define ATA_STATUS 7
#define ATA_COMMAND 7

#define STATUS_ERROR 0x01
#define STATUS_DATA_READY 0x08
#define STATUS_FAULT 0x20
#define STATUS_BUSY 0x80

#define COMMAND_READ 0x20
#define COMMAND_READ_48 0x24
#define COMMAND_WRITE 0x30
#define COMMAND_WRITE_48 0x34
#define COMMAND_FLUSH 0xE7
#define COMMAND_IDENTIFY 0xEC

// Reading a port takes about a microsecond, so this is roughly 10 seconds:
// long enough for a sleeping disk to start spinning.
#define TIMEOUT 10000000

static const uint16_t channel_ports[2] = { 0x1F0, 0x170 };
static const uint16_t control_ports[2] = { 0x3F6, 0x376 };

// A disk's id is its channel * 2 + drive (0 or 1).
static uint16_t base_port(uint32_t id) {
    return channel_ports[id / 2];
}

// The disk needs a moment before its status is right.
static void short_wait(uint32_t id) {
    for (int i = 0; i < 4; i++) {
        port_read(control_ports[id / 2]);
    }
}

static bool wait_until_ready(uint32_t id) {
    short_wait(id);

    for (int i = 0; i < TIMEOUT; i++) {
        if (!(port_read(base_port(id) + ATA_STATUS) & STATUS_BUSY)) {
            return true;
        }
    }

    return false;
}

static bool wait_for_data(uint32_t id) {
    short_wait(id);

    for (int i = 0; i < TIMEOUT; i++) {
        uint8_t status = port_read(base_port(id) + ATA_STATUS);

        if (status & STATUS_BUSY) {
            continue;
        }
        if (status & (STATUS_ERROR | STATUS_FAULT)) {
            return false;
        }
        if (status & STATUS_DATA_READY) {
            return true;
        }
    }

    return false;
}

static bool wait_until_done(uint32_t id) {
    return wait_until_ready(id) && !(port_read(base_port(id) + ATA_STATUS) & (STATUS_ERROR | STATUS_FAULT));
}

static bool select_drive(uint32_t id, uint8_t value) {
    if (!wait_until_ready(id)) {
        return false;
    }

    port_write(base_port(id) + ATA_DRIVE, value | (id % 2) << 4);
    return wait_until_ready(id);
}

// Ask for sectors to be read or written. Then the first one is ready.
static bool start_transfer(struct BlockDevice* device, uint64_t sector, uint8_t count, uint8_t command, uint8_t command_48) {
    uint16_t port = base_port(device->id);

    if (sector >= device->num_sectors || count > device->num_sectors - sector) {
        return false;
    }

    if (sector + count <= (1 << 28)) {
        if (!select_drive(device->id, 0xE0 | sector >> 24)) {
            return false;
        }
    } else {
        // bigger numbers are sent in two halves, high half first
        if (!select_drive(device->id, 0x40)) {
            return false;
        }
        port_write(port + ATA_COUNT, 0);
        port_write(port + ATA_LBA_LOW, sector >> 24);
        port_write(port + ATA_LBA_MIDDLE, sector >> 32);
        port_write(port + ATA_LBA_HIGH, sector >> 40);
        command = command_48;
    }

    port_write(port + ATA_COUNT, count);
    port_write(port + ATA_LBA_LOW, sector);
    port_write(port + ATA_LBA_MIDDLE, sector >> 8);
    port_write(port + ATA_LBA_HIGH, sector >> 16);
    port_write(port + ATA_COMMAND, command);

    return wait_for_data(device->id);
}

static bool ata_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    if (count == 0 || count > BLOCK_MOST_SECTORS || !start_transfer(device, sector, count, COMMAND_READ, COMMAND_READ_48)) {
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        if (i > 0 && !wait_for_data(device->id)) {
            return false;
        }
        port_read_words(base_port(device->id) + ATA_DATA, (uint8_t*) data + i * SECTOR_SIZE, SECTOR_SIZE / 2);
    }
    return true;
}

static bool ata_read(struct BlockDevice* device, uint64_t sector, void* data) {
    return ata_read_many(device, sector, 1, data);
}

static bool ata_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    if (!start_transfer(device, sector, 1, COMMAND_WRITE, COMMAND_WRITE_48)) {
        return false;
    }

    port_write_words(base_port(device->id) + ATA_DATA, data, SECTOR_SIZE / 2);
    return wait_until_done(device->id);
}

static bool ata_flush(struct BlockDevice* device) {
    if (!select_drive(device->id, 0xE0)) {
        return false;
    }

    port_write(base_port(device->id) + ATA_COMMAND, COMMAND_FLUSH);
    return wait_until_done(device->id);
}

static bool identify(uint32_t id, struct BlockDevice* disk) {
    uint16_t port = base_port(id);
    uint16_t info[SECTOR_SIZE / 2];

    // with nothing connected, every bit reads as 1
    if (port_read(port + ATA_STATUS) == 0xFF) {
        return false;
    }

    if (!select_drive(id, 0xA0)) {
        return false;
    }

    port_write(port + ATA_COUNT, 0);
    port_write(port + ATA_LBA_LOW, 0);
    port_write(port + ATA_LBA_MIDDLE, 0);
    port_write(port + ATA_LBA_HIGH, 0);
    port_write(port + ATA_COMMAND, COMMAND_IDENTIFY);

    short_wait(id);
    if (port_read(port + ATA_STATUS) == 0) {
        return false; // no drive here
    }

    // CD drives report an error to this command
    if (!wait_for_data(id)) {
        return false;
    }
    port_read_words(port + ATA_DATA, info, SECTOR_SIZE / 2);

    bool has_lba = info[49] & (1 << 9);
    bool has_large_sectors = (info[106] & 0xC000) == 0x4000 && (info[106] & (1 << 12));
    if (!has_lba || has_large_sectors) {
        return false;
    }

    memset(disk, 0, sizeof(*disk));
    disk->id = id;
    disk->read = ata_read;
    disk->read_many = ata_read_many;
    disk->write = ata_write;
    disk->flush = ata_flush;
    disk->num_sectors = info[60] | (uint32_t) info[61] << 16;
    if ((info[83] & 0xC400) == 0x4400) {
        disk->num_sectors = info[100] | (uint64_t) info[101] << 16 | (uint64_t) info[102] << 32 | (uint64_t) info[103] << 48;
    }

    // each pair of letters in the name is swapped, with spaces at the end
    for (int i = 0; i < 20; i++) {
        disk->name[i * 2] = info[27 + i] >> 8;
        disk->name[i * 2 + 1] = info[27 + i] & 0xFF;
    }
    for (int i = 39; i >= 0 && (disk->name[i] == ' ' || disk->name[i] == '\0'); i--) {
        disk->name[i] = '\0';
    }

    return disk->num_sectors > 0;
}

int ata_find_disks(struct BlockDevice disks[ATA_MAX_DISKS]) {
    int count = 0;

    for (uint32_t id = 0; id < ATA_MAX_DISKS; id++) {
        // we check the status ourselves instead of using interrupts
        port_write(control_ports[id / 2], 0x02);

        if (identify(id, &disks[count])) {
            count++;
        }
    }

    return count;
}
