#pragma once

#include "graphics.h"

#include <stdbool.h>
#include <stdint.h>

// Draw in graphics mode. Everything is drawn in a picture in memory first, and
// then shown in one go, with the mouse pointer on top. So nothing flickers, and
// moving the pointer never damages what is below it.
//
// Anything outside the screen is left out.

#define FONT_WIDTH 8
#define FONT_HEIGHT 16

// Characters: 16 rows of 8 pixels each
typedef const uint8_t Font[256][FONT_HEIGHT];

// False if there isn't enough memory.
bool canvas_start(const struct Graphics* graphics);
void canvas_end();

int canvas_width();
int canvas_height();

void canvas_fill(int x, int y, int width, int height, uint32_t color);
void canvas_char(int x, int y, const uint8_t rows[FONT_HEIGHT], uint32_t color, uint32_t background);
void canvas_text(int x, int y, const char* text, Font font, uint32_t color, uint32_t background);

// Copy a part of the picture to the screen.
void canvas_show(int x, int y, int width, int height);

// These also show the change.
void canvas_move_pointer(int x, int y);
void canvas_hide_pointer();
