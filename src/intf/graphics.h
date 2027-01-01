#pragma once

#include <stdbool.h>
#include <stdint.h>

// A screen made of pixels instead of letters. Each pixel is 0xRRGGBB.
struct Graphics {
    uint32_t* memory; // slow to read, so only write
    uint32_t width;
    uint32_t height;
    uint32_t row_length; // in pixels; can be more than the width
};

// Switch to graphics. The size is width | height << 16. If this computer doesn't have
// that one, or it is 0, another is used. False if it has none that fits, and then the
// text screen is there.
bool graphics_start(struct Graphics* graphics, uint32_t size);

// The sizes to choose from, smallest first. Only after graphics_start.
#define GRAPHICS_MOST_SIZES 32
int graphics_get_sizes(uint32_t sizes[GRAPHICS_MOST_SIZES]);

// Can the size only be changed while the computer starts?
bool graphics_needs_restart();

// The biggest that we can use
#define GRAPHICS_MAX_WIDTH 3840
#define GRAPHICS_MAX_HEIGHT 2160

// Switch to an empty text screen.
void graphics_end();
