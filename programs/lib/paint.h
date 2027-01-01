#pragma once

#include "window.h"

// For programs that draw their whole window with pixels, in the style of the desktop.
// Colors are 0xRRGGBB. Things to click on are measured in cells of 8 x 16 pixels, since
// that is how exact the mouse is.
//
// Call paint_start at the beginning, and again after KEY_CHANGED. It forgets everything in
// room.h. What is taken from there later must be gone before the next paint_start.

#define PAINT_FACE 0xC0C0C0
#define PAINT_LIGHT 0xFFFFFF
#define PAINT_SHADOW 0x707070
#define PAINT_TEXT 0x000000
#define PAINT_CHOSEN 0x8A3B12 // behind PAINT_LIGHT text
#define PAINT_WEAK 0x606060

extern int paint_width; // pixels
extern int paint_height;

bool paint_start(); // false if there isn't enough memory

// Everything outside the window is ignored.
void paint_fill(int x, int y, int width, int height, uint32_t color);
void paint_box(int x, int y, int width, int height, bool is_pressed); // like a button
void paint_text(int x, int y, const char* text, uint32_t color);

// The same, but not wider than this. Then it ends with "..".
void paint_text_in(int x, int y, int width, const char* text, uint32_t color);

// Draw a small picture of 16 x 16. Each letter is one from the colors: 'a' is the first. A
// space shows what is behind it. Scale 2 makes it 32 x 32.
void paint_icon(int x, int y, const char* const rows[16], const uint32_t* colors, int scale);

// ---- Things to click on ----

void paint_forget_spots(); // call before drawing everything again

// The last spot is on top.
void paint_spot(int column, int row, int columns, int rows, int key);

// A button in two rows. It is as wide as its text and two cells. Returns the column after
// it.
int paint_button(int column, int row, const char* text, int key, bool is_enabled);

void paint_show();

#define PAINT_NOTHING -1 // a click on nothing

// Wait for a key, or the key of a spot.
int paint_read_key();

// The same, but 0 if nothing happens for this long. For programs that show something new
// from time to time. This needs Folf-OS 2.0 or newer.
int paint_read_key_within(uint32_t ms);
