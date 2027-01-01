#include "picture.h"
#include "room.h"


const char* picture_make(struct Picture* picture, uint64_t width, uint64_t height, uint32_t** pixels) {
    if (width == 0 || height == 0) {
        return PICTURE_DAMAGED;
    }
    if (width > PICTURE_MAX_SIDE || height > PICTURE_MAX_SIDE || width * height > PICTURE_MAX_PIXELS) {
        return "the picture is too big";
    }
    *pixels = room_take(width * height * sizeof(uint32_t));
    if (*pixels == NULL) {
        return PICTURE_NO_MEMORY;
    }
    *picture = (struct Picture) { .first = *pixels, .step_x = 1, .step_y = width, .width = width, .height = height };
    return NULL;
}

const char* picture_read(const uint8_t* data, size_t size, struct Picture* picture) {
    if (size >= 8 && memcmp(data, "\x89PNG\r\n\x1A\n", 8) == 0) {
        return png_read(data, size, picture);
    }
    if (size >= 3 && memcmp(data, "\xFF\xD8\xFF", 3) == 0) {
        return jpeg_read(data, size, picture);
    }
    if (size >= 2 && memcmp(data, "BM", 2) == 0) {
        return bmp_read(data, size, picture);
    }
    return "not a PNG, JPEG or BMP picture";
}

bool picture_is_name(const char* name) {
    static const char* const ends[] = { ".png", ".jpg", ".jpeg", ".bmp" };
    size_t length = strlen(name);

    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
        size_t end = strlen(ends[i]);
        size_t same = 0;

        while (length > end && same < end) {
            char letter = name[length - end + same];
            if ((letter >= 'A' && letter <= 'Z' ? letter + 32 : letter) != ends[i][same]) {
                break;
            }
            same++;
        }
        if (same == end) {
            return true;
        }
    }
    return false;
}

static uint32_t mix(uint32_t a, uint32_t b, uint32_t part) {
    uint32_t result = 0;

    for (int shift = 0; shift < 24; shift += 8) {
        result |= ((a >> shift & 255) * (256 - part) + (b >> shift & 255) * part + 128) >> 8 << shift;
    }
    return result;
}

// The color between pixels. The place is in 1/256 pixels, from the middle of the
// first one.
static uint32_t get_between(const struct Picture* picture, int64_t x, int64_t y) {
    x = x < 0 ? 0 : x;
    y = y < 0 ? 0 : y;
    int64_t right = x / 256 + 1 < picture->width ? picture->step_x : 0;
    int64_t down = y / 256 + 1 < picture->height ? picture->step_y : 0;
    const uint32_t* pixel = picture->first + x / 256 * picture->step_x + y / 256 * picture->step_y;

    return mix(mix(pixel[0], pixel[right], x % 256), mix(pixel[down], pixel[down + right], x % 256), y % 256);
}

// Smaller: each new pixel is the average of the old ones in its place.
// Bigger: colors between the old ones.
void picture_scale(const struct Picture* picture, int x, int y, int width, int height, uint32_t* to, int row, int to_width, int to_height) {
    bool is_bigger = to_width > width && to_height > height;

    for (int to_y = 0; to_y < to_height; to_y++) {
        for (int to_x = 0; to_x < to_width && is_bigger; to_x++) {
            to[(int64_t) to_y * row + to_x] = get_between(picture, x * 256ll + (2ll * to_x + 1) * 128 * width / to_width - 128,
                y * 256ll + (2ll * to_y + 1) * 128 * height / to_height - 128);
        }
        if (is_bigger) {
            continue;
        }
        int top = y + (int64_t) to_y * height / to_height;
        int bottom = y + (int64_t) (to_y + 1) * height / to_height;

        for (int to_x = 0; to_x < to_width; to_x++) {
            int left = x + (int64_t) to_x * width / to_width;
            int right = x + (int64_t) (to_x + 1) * width / to_width;
            uint64_t red = 0, green = 0, blue = 0, count = 0;

            for (int from_y = top; from_y < bottom || from_y == top; from_y++) {
                const uint32_t* from = picture->first + from_y * picture->step_y + left * picture->step_x;

                for (int from_x = left; from_x < right || from_x == left; from_x++) {
                    red += *from >> 16 & 255;
                    green += *from >> 8 & 255;
                    blue += *from & 255;
                    count++;
                    from += picture->step_x;
                }
            }
            to[(int64_t) to_y * row + to_x] = (red + count / 2) / count << 16 | (green + count / 2) / count << 8 | (blue + count / 2) / count;
        }
    }
}
