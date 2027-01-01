#pragma once

#include "folf.h"

// Reads PNG, JPEG and BMP files. They often come from strangers, so nothing in
// them is trusted.

struct Picture {
    const uint32_t* first; // the pixel at the left top, 0xRRGGBB
    int64_t step_x; // pixels in memory to the next one on the right
    int64_t step_y; // and to the one below
    int width;
    int height;
};

// The pixels are in memory from room.h. Returns what is wrong, or NULL if it
// worked.
const char* picture_read(const uint8_t* data, size_t size, struct Picture* picture);

// Does the name end like one of those files?
bool picture_is_name(const char* name);

// Draw a part of a picture in another size. Row is the length of a row in to.
void picture_scale(const struct Picture* picture, int x, int y, int width, int height, uint32_t* to, int row, int to_width, int to_height);

// ---- Shared by the files below ----

#define PICTURE_MAX_SIDE 20000
#define PICTURE_MAX_PIXELS 60000000
#define PICTURE_DAMAGED "the picture is damaged"
#define PICTURE_NO_MEMORY "not enough memory for this picture"

// Check the size, and get memory for the pixels.
const char* picture_make(struct Picture* picture, uint64_t width, uint64_t height, uint32_t** pixels);

const char* png_read(const uint8_t* data, size_t size, struct Picture* picture);
const char* jpeg_read(const uint8_t* data, size_t size, struct Picture* picture);
const char* bmp_read(const uint8_t* data, size_t size, struct Picture* picture);

// Unpack what PNG files contain (zlib). True if it gave exactly to_size bytes.
bool inflate(const uint8_t* data, size_t size, uint8_t* to, size_t to_size);
