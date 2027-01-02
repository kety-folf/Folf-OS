#include "other_files.h"
#include "string.h"

#include <stddef.h>

static const struct OtherKind* const kinds[] = { &ntfs_kind, &ext4_kind, &btrfs_kind };

bool other_mount(struct FatVolume* volume, struct BlockDevice* device, uint64_t start, uint64_t num_sectors) {
    if (start >= device->num_sectors) {
        return false;
    }
    if (num_sectors > device->num_sectors - start) {
        num_sectors = device->num_sectors - start;
    }

    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        memset(volume, 0, sizeof(*volume));
        volume->device = device;
        volume->start = start;
        volume->num_sectors = num_sectors;
        if (kinds[i]->mount(volume)) {
            volume->other = kinds[i];
            return true;
        }
        kinds[i]->unmount(volume); // it can have stopped halfway
    }
    return false;
}

void other_unmount(struct FatVolume* volume) {
    if (volume->other != NULL) {
        volume->other->unmount(volume);
        volume->other = NULL;
    }
}

enum FatResult other_read_bytes(struct FatVolume* volume, uint64_t position, uint64_t size, void* to) {
    struct BlockDevice* device = volume->device;
    uint64_t end = volume->num_sectors * SECTOR_SIZE;
    uint8_t* data = to;

    if (position > end || size > end - position) {
        return FAT_DAMAGED;
    }

    while (size > 0) {
        uint64_t sector = volume->start + position / SECTOR_SIZE;
        uint32_t offset = position % SECTOR_SIZE;
        uint64_t length;

        if (offset == 0 && size >= SECTOR_SIZE) {
            uint64_t count = size / SECTOR_SIZE;

            count = device->read_many == NULL ? 1 : count < BLOCK_MOST_SECTORS ? count : BLOCK_MOST_SECTORS;
            if (!(count == 1 ? device->read(device, sector, data) : device->read_many(device, sector, count, data))) {
                return FAT_DEVICE_ERROR;
            }
            length = count * SECTOR_SIZE;
        } else {
            uint8_t part[SECTOR_SIZE];

            if (!device->read(device, sector, part)) {
                return FAT_DEVICE_ERROR;
            }
            length = SECTOR_SIZE - offset < size ? SECTOR_SIZE - offset : size;
            memcpy(data, part + offset, length);
        }
        data += length;
        position += length;
        size -= length;
    }
    return FAT_OK;
}

enum FatResult other_write_bytes(struct FatVolume* volume, uint64_t position, uint64_t size, const uint8_t* data) {
    struct BlockDevice* device = volume->device;
    uint64_t end = volume->num_sectors * SECTOR_SIZE;

    if (!volume->can_write || position % SECTOR_SIZE != 0 || size % SECTOR_SIZE != 0 || position > end || size > end - position) {
        return FAT_DAMAGED;
    }
    for (uint64_t sector = volume->start + position / SECTOR_SIZE; size > 0;) {
        uint64_t count = size / SECTOR_SIZE;

        count = device->write_many == NULL ? 1 : count < BLOCK_MOST_SECTORS ? count : BLOCK_MOST_SECTORS;
        if (!(count == 1 ? device->write(device, sector, data) : device->write_many(device, sector, count, data))) {
            return FAT_DEVICE_ERROR;
        }
        sector += count;
        data += count * SECTOR_SIZE;
        size -= count * SECTOR_SIZE;
    }
    return FAT_OK;
}

enum FatResult other_read(struct FatVolume* volume, FatPlace file, uint64_t sector, uint32_t count, uint8_t* data) {
    uint64_t position = sector * SECTOR_SIZE;
    uint64_t left = (uint64_t) count * SECTOR_SIZE;

    while (left > 0) {
        struct OtherPiece piece = { 0 };
        enum FatResult result = volume->other->find_piece(volume, file, position, &piece);

        if (result == FAT_OK && piece.length == 0) {
            result = FAT_DAMAGED;
        }
        uint64_t length = piece.length < left ? piece.length : left;
        if (result == FAT_OK && piece.data != NULL) {
            memcpy(data, piece.data, length);
        } else if (result == FAT_OK && piece.place == 0) {
            memset(data, 0, length);
        } else if (result == FAT_OK) {
            result = other_read_bytes(volume, piece.place, length, data);
        }
        if (result != FAT_OK) {
            return result;
        }
        data += length;
        position += length;
        left -= length;
    }
    return FAT_OK;
}

void other_set_size(struct FatVolume* volume, uint64_t bytes, uint32_t cluster_size) {
    volume->sectors_per_cluster = cluster_size / SECTOR_SIZE;
    while (bytes / SECTOR_SIZE / volume->sectors_per_cluster >= UINT32_MAX) {
        volume->sectors_per_cluster *= 2;
    }
    volume->num_clusters = bytes / SECTOR_SIZE / volume->sectors_per_cluster;
}

enum FatResult other_give_free(struct FatVolume* volume, uint64_t bytes, uint32_t* start, uint32_t* num_free) {
    uint64_t clusters = bytes / SECTOR_SIZE / volume->sectors_per_cluster;

    *num_free = clusters < volume->num_clusters ? clusters : volume->num_clusters;
    *start = 0;
    return FAT_OK;
}

void other_add_letter(char name[FAT_NAME_SIZE], uint32_t letter) {
    size_t length = strlen(name);

    if (length < FAT_NAME_SIZE - 1) {
        name[length] = letter >= ' ' && letter < 127 ? (char) letter : '?';
        name[length + 1] = '\0';
    }
}

void other_copy_name(char name[FAT_NAME_SIZE], const uint8_t* text, uint32_t length) {
    uint32_t used = 0;

    for (uint32_t i = 0; i < length && used < FAT_NAME_SIZE - 1; i++) {
        // the second and later bytes of a letter start with the bits 10
        if ((text[i] & 0xC0) != 0x80) {
            name[used++] = text[i] >= ' ' && text[i] < 127 ? (char) text[i] : '?';
        }
    }
    name[used] = '\0';
}

uint32_t crc32c(uint32_t crc, const void* data, size_t size) {
    static uint32_t table[256];
    const uint8_t* bytes = data;

    if (table[1] == 0) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t value = i;
            for (int bit = 0; bit < 8; bit++) {
                value = value >> 1 ^ (value & 1 ? 0x82F63B78 : 0);
            }
            table[i] = value;
        }
    }
    for (size_t i = 0; i < size; i++) {
        crc = crc >> 8 ^ table[(crc ^ bytes[i]) & 0xFF];
    }
    return crc;
}
