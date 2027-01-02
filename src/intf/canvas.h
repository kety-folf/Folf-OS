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

// Only draw in this part of the picture from now on. At first, that is all of it.
void canvas_set_clip(int x, int y, int width, int height);

void canvas_fill(int x, int y, int width, int height, uint32_t color);
void canvas_char(int x, int y, const uint8_t rows[FONT_HEIGHT], uint32_t color, uint32_t background);
// The same in another size
void canvas_big_char(int x, int y, int width, int height, const uint8_t rows[FONT_HEIGHT], uint32_t color, uint32_t background);

// Copy pixels, row after row.
void canvas_picture(int x, int y, int width, int height, const uint32_t* pixels);

void canvas_text(int x, int y, const char* text, Font font, uint32_t color, uint32_t background);

// The same, but leave what is behind the letters.
void canvas_text_only(int x, int y, const char* text, Font font, uint32_t color);

// Copy a part of the picture to the screen.
void canvas_show(int x, int y, int width, int height);

enum PointerShape {
    POINTER_ARROW,
    POINTER_LEFT_RIGHT,
    POINTER_UP_DOWN,
    POINTER_FALLING, // from left top to right bottom
    POINTER_RISING,
    POINTER_FILES, // an arrow that holds something
    POINTER_TEXT,
};

// These also show the change.
void canvas_move_pointer(int x, int y, enum PointerShape shape);
void canvas_hide_pointer();
