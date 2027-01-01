#include "screen_size.h"
#include "string.h"

#include <stddef.h>

// The loader for UEFI uses this too (see src/uefi), so it can't use much else.

// Read something like "1920x1080". Returns 0 if it is something else.
static uint32_t read_size(const uint8_t* text, uint32_t length) {
    uint32_t numbers[2] = { 0, 0 };
    int which = 0;

    for (uint32_t i = 0; i < length && text[i] != '\n' && text[i] != '\r'; i++) {
        if (text[i] == 'x' && which == 0) {
            which = 1;
        } else if (text[i] >= '0' && text[i] <= '9' && numbers[which] < 1000) {
            numbers[which] = numbers[which] * 10 + text[i] - '0';
        } else {
            return 0;
        }
    }
    return numbers[0] != 0 && numbers[1] != 0 ? numbers[0] | numbers[1] << 16 : 0;
}

uint32_t screen_size_read(struct FatVolume* volume) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;

    if (fat_find(volume, SCREEN_SIZE_PATH, &entry) != FAT_OK || entry.is_folder || entry.size == 0) {
        return 0;
    }
    fat_open(volume, &entry, &file);
    return fat_read(&file, data, &length) == FAT_OK ? read_size(data, length) : 0;
}

static size_t add_number(char* text, uint32_t number) {
    size_t length = number >= 10 ? add_number(text, number / 10) : 0;

    text[length] = '0' + number % 10;
    return length + 1;
}

// The file is always one sector, which disks write in one go.
enum FatResult screen_size_write(struct FatVolume* volume, uint32_t size) {
    char data[SECTOR_SIZE];
    struct FatEntry entry;

    memset(data, ' ', sizeof(data));
    size_t length = add_number(data, size & 0xFFFF);
    data[length++] = 'x';
    length += add_number(data + length, size >> 16);
    data[length] = '\n';

    enum FatResult result = fat_find(volume, SCREEN_SIZE_PATH, &entry);
    if (result == FAT_OK && entry.size == SECTOR_SIZE) {
        return fat_rewrite_sector(volume, &entry, (const uint8_t*) data);
    }
    if (result == FAT_OK) {
        result = fat_remove(volume, &entry); // not made by us
    }
    return result == FAT_OK || result == FAT_NOT_FOUND ? fat_write_whole(volume, SCREEN_SIZE_PATH, (const uint8_t*) data, sizeof(data))
        : result;
}
