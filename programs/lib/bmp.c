#include "picture.h"

#define FILE_HEADER 14
#define PLAIN 0
#define WITH_MASKS 3

static uint32_t get16(const uint8_t* data) {
    return data[0] | data[1] << 8;
}

static uint32_t get32(const uint8_t* data) {
    return get16(data) | get16(data + 2) << 16;
}

// Get one color out of a pixel, as a number up to 255.
static uint32_t get_part(uint32_t pixel, uint32_t mask) {
    if (mask == 0) {
        return 0;
    }
    while ((mask & 1) == 0) {
        mask >>= 1;
        pixel >>= 1;
    }
    return (uint64_t) (pixel & mask) * 255 / mask;
}

const char* bmp_read(const uint8_t* data, size_t size, struct Picture* picture) {
    uint32_t masks[3] = { 0xFF0000, 0xFF00, 0xFF };
    uint32_t colors[256] = { 0 };
    uint32_t* pixels;

    if (size < FILE_HEADER + 40) {
        return PICTURE_DAMAGED;
    }
    uint32_t start = get32(data + 10);
    uint32_t header = get32(data + 14);
    int32_t width = get32(data + 18);
    int32_t height = get32(data + 22);
    uint32_t bits = get16(data + 28);
    uint32_t packing = get32(data + 30);
    uint32_t num_colors = get32(data + 46);
    bool is_top_first = height < 0;

    if (header < 40 || header > size - FILE_HEADER || width <= 0 || height == INT32_MIN) {
        return PICTURE_DAMAGED;
    }
    if ((bits != 1 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32)
        || (packing != PLAIN && !(packing == WITH_MASKS && (bits == 16 || bits == 32)))) {
        return "this kind of BMP isn't supported";
    }
    if (packing == WITH_MASKS) {
        if (size < FILE_HEADER + 52) {
            return PICTURE_DAMAGED;
        }
        for (int i = 0; i < 3; i++) {
            masks[i] = get32(data + FILE_HEADER + 40 + 4 * i);
        }
    } else if (bits == 16) {
        masks[0] = 0x7C00;
        masks[1] = 0x3E0;
        masks[2] = 0x1F;
    }
    if (bits <= 8) {
        num_colors = num_colors == 0 || num_colors > 1u << bits ? 1u << bits : num_colors;
        if (num_colors * 4 > size - FILE_HEADER - header) {
            return PICTURE_DAMAGED;
        }
        for (uint32_t i = 0; i < num_colors; i++) {
            colors[i] = get32(data + FILE_HEADER + header + 4 * i) & 0xFFFFFF;
        }
    }

    height = is_top_first ? -height : height;
    const char* problem = picture_make(picture, width, height, &pixels);
    if (problem != NULL) {
        return problem;
    }
    uint64_t row = ((uint64_t) width * bits + 31) / 32 * 4;
    if (start > size || row * height > size - start) {
        return PICTURE_DAMAGED;
    }

    for (int32_t y = 0; y < height; y++) {
        const uint8_t* from = data + start + row * (is_top_first ? y : height - 1 - y);

        for (int32_t x = 0; x < width; x++) {
            uint32_t pixel;

            if (bits <= 8) {
                pixel = colors[from[(uint64_t) x * bits / 8] >> (8 - bits - x * bits % 8) & ((1 << bits) - 1)];
            } else if (bits == 24) {
                pixel = from[3 * x] | from[3 * x + 1] << 8 | from[3 * x + 2] << 16;
            } else {
                pixel = bits == 16 ? get16(from + 2 * x) : get32(from + 4 * x);
                pixel = get_part(pixel, masks[0]) << 16 | get_part(pixel, masks[1]) << 8 | get_part(pixel, masks[2]);
            }
            *pixels++ = pixel;
        }
    }
    return NULL;
}
