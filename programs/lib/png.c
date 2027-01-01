#include "picture.h"
#include "room.h"

enum Kind {
    KIND_GRAY = 0,
    KIND_COLOR = 2,
    KIND_LIST = 3, // numbers from a list of colors
    KIND_GRAY_ALPHA = 4, // alpha is how solid a pixel is
    KIND_COLOR_ALPHA = 6,
};

struct Png {
    uint32_t width;
    uint32_t height;
    int depth; // bits for each number
    int kind;
    int numbers; // for each pixel
    uint32_t colors[256];
    uint8_t alphas[256];
    bool has_clear; // one color is see-through
    uint16_t clear[3];
};

static uint32_t get32(const uint8_t* data) {
    return (uint32_t) data[0] << 24 | data[1] << 16 | data[2] << 8 | data[3];
}

static uint64_t row_size(const struct Png* png, uint32_t width) {
    return ((uint64_t) width * png->numbers * png->depth + 7) / 8;
}

// Each byte is stored as the difference with what its neighbours predict.
static bool undo_filters(uint8_t* data, uint64_t row, uint32_t height, int step) {
    const uint8_t* above = NULL;

    for (uint32_t y = 0; y < height; y++) {
        int filter = *data++;

        if (filter > 4) {
            return false;
        }
        for (uint64_t i = 0; i < row && filter != 0; i++) {
            int left = i >= (uint64_t) step ? data[i - step] : 0;
            int up = above != NULL ? above[i] : 0;
            int corner = above != NULL && i >= (uint64_t) step ? above[i - step] : 0;
            int guess = filter == 1 ? left : filter == 2 ? up : (left + up) / 2;

            if (filter == 4) {
                // the one that is closest to left + up - corner
                int from_left = up > corner ? up - corner : corner - up;
                int from_up = left > corner ? left - corner : corner - left;
                int both = left + up - 2 * corner;
                int from_corner = both < 0 ? -both : both;
                guess = from_left <= from_up && from_left <= from_corner ? left : from_up <= from_corner ? up : corner;
            }
            data[i] += guess;
        }
        above = data;
        data += row;
    }
    return true;
}

static uint32_t get_number(const struct Png* png, const uint8_t* row, uint64_t place) {
    if (png->depth == 16) {
        return row[2 * place] << 8 | row[2 * place + 1];
    }
    if (png->depth == 8) {
        return row[place];
    }
    return row[place * png->depth / 8] >> (8 - png->depth - place * png->depth % 8) & ((1 << png->depth) - 1);
}

// What is see-through becomes white.
static uint32_t on_white(uint32_t color, uint32_t alpha) {
    uint32_t result = 0;

    if (alpha == 255) {
        return color;
    }
    for (int shift = 0; shift < 24; shift += 8) {
        result |= ((color >> shift & 255) * alpha + 255 * (255 - alpha) + 127) / 255 << shift;
    }
    return result;
}

static uint32_t get_pixel(const struct Png* png, const uint8_t* row, uint32_t x) {
    uint32_t values[4] = { 0 };
    bool is_clear = png->has_clear;

    for (int i = 0; i < png->numbers; i++) {
        values[i] = get_number(png, row, (uint64_t) x * png->numbers + i);
    }
    if (png->kind == KIND_LIST) {
        return on_white(png->colors[values[0]], png->alphas[values[0]]);
    }
    for (int i = 0; i < png->numbers; i++) {
        is_clear = is_clear && i < 3 && values[i] == png->clear[i];
        values[i] = png->depth == 16 ? values[i] >> 8 : values[i] * 255 / ((1 << png->depth) - 1);
    }

    uint32_t alpha = is_clear ? 0 : png->kind == KIND_GRAY_ALPHA ? values[1] : png->kind == KIND_COLOR_ALPHA ? values[3] : 255;
    if (png->kind == KIND_GRAY || png->kind == KIND_GRAY_ALPHA) {
        return on_white(values[0] * 0x010101, alpha);
    }
    return on_white(values[0] << 16 | values[1] << 8 | values[2], alpha);
}

// A picture can be stored as 7 smaller ones, each with some of the pixels.
struct Pass {
    uint32_t x;
    uint32_t y;
    uint32_t step_x;
    uint32_t step_y;
};
static const struct Pass whole[1] = { { 0, 0, 1, 1 } };
static const struct Pass parts[7] = { { 0, 0, 8, 8 }, { 4, 0, 8, 8 }, { 0, 4, 4, 8 }, { 2, 0, 4, 4 }, { 0, 2, 2, 4 }, { 1, 0, 2, 2 }, { 0, 1, 1, 2 } };

static uint32_t count(uint32_t size, uint32_t start, uint32_t step) {
    return size > start ? (size - start + step - 1) / step : 0;
}

static const char* read_pixels(const struct Png* png, const uint8_t* packed, size_t packed_size, bool is_in_parts, struct Picture* picture) {
    const struct Pass* passes = is_in_parts ? parts : whole;
    int num_passes = is_in_parts ? 7 : 1;
    uint64_t size = 0;
    uint32_t* pixels;

    const char* problem = picture_make(picture, png->width, png->height, &pixels);
    if (problem != NULL) {
        return problem;
    }
    for (int i = 0; i < num_passes; i++) {
        uint32_t width = count(png->width, passes[i].x, passes[i].step_x);
        size += width == 0 ? 0 : (row_size(png, width) + 1) * count(png->height, passes[i].y, passes[i].step_y);
    }
    uint8_t* data = room_take(size);
    if (data == NULL) {
        return PICTURE_NO_MEMORY;
    }
    if (!inflate(packed, packed_size, data, size)) {
        return PICTURE_DAMAGED;
    }

    for (int i = 0; i < num_passes; i++) {
        uint32_t width = count(png->width, passes[i].x, passes[i].step_x);
        uint32_t height = count(png->height, passes[i].y, passes[i].step_y);
        uint64_t row = row_size(png, width);
        int step = png->numbers * png->depth / 8;

        if (width == 0) {
            continue;
        }
        if (!undo_filters(data, row, height, step > 0 ? step : 1)) {
            return PICTURE_DAMAGED;
        }
        for (uint32_t y = 0; y < height; y++) {
            uint32_t* to = pixels + (uint64_t) (passes[i].y + y * passes[i].step_y) * png->width + passes[i].x;

            data++; // the filter
            for (uint32_t x = 0; x < width; x++) {
                to[(uint64_t) x * passes[i].step_x] = get_pixel(png, data, x);
            }
            data += row;
        }
    }
    return NULL;
}

static bool read_header(struct Png* png, const uint8_t* data, uint32_t length, bool* is_in_parts) {
    if (length != 13) {
        return false;
    }
    png->width = get32(data);
    png->height = get32(data + 4);
    png->depth = data[8];
    png->kind = data[9];
    *is_in_parts = data[12] == 1;

    bool is_small = png->depth == 1 || png->depth == 2 || png->depth == 4;
    bool is_known = png->depth == 8 || (png->depth == 16 && png->kind != KIND_LIST)
        || (is_small && (png->kind == KIND_GRAY || png->kind == KIND_LIST));
    switch (png->kind) {
        case KIND_GRAY:
        case KIND_LIST: png->numbers = 1; break;
        case KIND_GRAY_ALPHA: png->numbers = 2; break;
        case KIND_COLOR: png->numbers = 3; break;
        case KIND_COLOR_ALPHA: png->numbers = 4; break;
        default: return false;
    }
    return is_known && data[10] == 0 && data[11] == 0 && data[12] <= 1;
}

const char* png_read(const uint8_t* data, size_t size, struct Picture* picture) {
    static struct Png png;
    bool is_in_parts = false;
    size_t position = 8;
    size_t packed_size = 0;

    memset(&png, 0, sizeof(png));
    memset(png.alphas, 255, sizeof(png.alphas));
    uint8_t* packed = room_take(size); // the pixels can be in many pieces
    if (packed == NULL) {
        return PICTURE_NO_MEMORY;
    }

    // pieces with their length, name, data and a checksum
    while (size - position >= 12) {
        uint32_t length = get32(data + position);
        const uint8_t* name = data + position + 4;
        const uint8_t* piece = name + 4;

        if (length > size - position - 12 || (png.width == 0 && memcmp(name, "IHDR", 4) != 0)) {
            return PICTURE_DAMAGED;
        }
        if (memcmp(name, "IHDR", 4) == 0) {
            if (png.width != 0 || !read_header(&png, piece, length, &is_in_parts) || png.width == 0) {
                return PICTURE_DAMAGED;
            }
        } else if (memcmp(name, "PLTE", 4) == 0) {
            for (uint32_t i = 0; i < 256 && 3 * i + 3 <= length; i++) {
                png.colors[i] = piece[3 * i] << 16 | piece[3 * i + 1] << 8 | piece[3 * i + 2];
            }
        } else if (memcmp(name, "tRNS", 4) == 0) {
            if (png.kind == KIND_LIST) {
                memcpy(png.alphas, piece, length < 256 ? length : 256);
            } else if ((png.kind == KIND_GRAY || png.kind == KIND_COLOR) && length >= 2u * png.numbers) {
                png.has_clear = true;
                for (int i = 0; i < png.numbers; i++) {
                    png.clear[i] = piece[2 * i] << 8 | piece[2 * i + 1];
                }
            }
        } else if (memcmp(name, "IDAT", 4) == 0) {
            memcpy(packed + packed_size, piece, length);
            packed_size += length;
        } else if (memcmp(name, "IEND", 4) == 0) {
            break;
        }
        position += length + 12;
    }
    return png.width == 0 ? PICTURE_DAMAGED : read_pixels(&png, packed, packed_size, is_in_parts, picture);
}
