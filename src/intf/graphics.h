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

// Switch to graphics. False if this computer has no mode that fits, and then
// nothing has changed.
bool graphics_start(struct Graphics* graphics);

// Switch to an empty text screen.
void graphics_end();
