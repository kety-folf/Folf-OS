#pragma once

// Unpack one of the drives in tests/drives, which tests/drives/make.py made.

#include "unpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t image_number(const uint8_t* data) { return data[0] | data[1] << 8 | data[2] << 16 | (uint32_t) data[3] << 24; }

// Returns NULL if something is wrong.
static uint8_t* load_drive_image(const char* path, uint64_t* num_sectors) {
    static uint8_t packed[1 << 20];
    FILE* file = fopen(path, "rb");
    size_t done;

    if (file == NULL) { return NULL; }
    size_t size = fread(packed, 1, sizeof(packed), file);
    fclose(file);
    size_t room = image_number(packed + 4);
    uint8_t* sectors = malloc(room);
    *num_sectors = image_number(packed);
    uint8_t* disk = calloc(*num_sectors, 512);
    if (!unpack_zlib(packed + 8, size - 8, sectors, room, &done) || done != room) { return NULL; }
    for (size_t i = 0; i < room; i += 4 + 512) { memcpy(disk + (uint64_t) image_number(sectors + i) * 512, sectors + i + 4, 512); }
    free(sectors);
    return disk;
}
