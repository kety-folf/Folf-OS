#include "disk_info.h"
#include "string.h"

#define NAME_LENGTH 40

bool disk_info_is_48_bit(const uint16_t info[SECTOR_SIZE / 2]) {
    return (info[83] & 0xC400) == 0x4400;
}

void disk_info_set_name(struct BlockDevice* disk, const char name[NAME_LENGTH]) {
    memcpy(disk->name, name, NAME_LENGTH);
    disk->name[NAME_LENGTH] = '\0';
    for (int i = NAME_LENGTH - 1; i >= 0 && (disk->name[i] == ' ' || disk->name[i] == '\0'); i--) {
        disk->name[i] = '\0';
    }
}

bool disk_info_read(const uint16_t info[SECTOR_SIZE / 2], struct BlockDevice* disk) {
    bool has_lba = info[49] & (1 << 9);
    bool has_large_sectors = (info[106] & 0xC000) == 0x4000 && (info[106] & (1 << 12));
    char name[NAME_LENGTH];

    memset(disk, 0, sizeof(*disk));
    if (!has_lba || has_large_sectors) {
        return false;
    }

    disk->num_sectors = info[60] | (uint32_t) info[61] << 16;
    if (disk_info_is_48_bit(info)) {
        disk->num_sectors = info[100] | (uint64_t) info[101] << 16 | (uint64_t) info[102] << 32 | (uint64_t) info[103] << 48;
    }

    // each pair of letters in the name is swapped
    for (int i = 0; i < NAME_LENGTH / 2; i++) {
        name[i * 2] = info[27 + i] >> 8;
        name[i * 2 + 1] = info[27 + i] & 0xFF;
    }
    disk_info_set_name(disk, name);

    return disk->num_sectors > 0;
}
