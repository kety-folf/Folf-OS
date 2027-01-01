#pragma once

#include <stdbool.h>
#include <stdint.h>

// What is behind the windows of the desktop: a color, with maybe a picture on
// it. The kernel doesn't read picture files. A program does that (see
// programs/lib/background.c), and the kernel only gets the pixels.

#define BACKGROUND_NORMAL_COLOR 0x1F6F78

void background_start(); // the normal color
void background_end(); // free the picture

// Draw a part of it.
void background_draw(int x, int y, int width, int height);

// ---- System calls ----

// The size of the desktop: width | height << 16
int64_t background_size();

// Use a color, and a picture of exactly that size unless the address is 0.
int64_t background_set(uint64_t color, uint64_t address, uint64_t size);
