#pragma once

#include "folf.h"

// For games with text graphics. Draw a picture, then show it all at once:
//
//   draw_clear(BLACK);
//   draw_text(30, 12, "Hello!", YELLOW, BLACK);
//   screen_show();
//
// The normal screen comes back when the program ends. Ctrl+Z pauses a game.
// Older versions of Folf-OS can't do this; there, screen_show returns false.

#define SCREEN_WIDTH 80
#define SCREEN_HEIGHT 25

// ---- Drawing ----
// Anything outside of the screen is skipped. Nothing is visible until
// screen_show. False if that isn't possible.

void draw_clear(enum Color background);
void draw_char(int x, int y, uint8_t character, enum Color color, enum Color background);
void draw_text(int x, int y, const char* text, enum Color color, enum Color background);
void draw_number(int x, int y, int64_t number, enum Color color, enum Color background);
bool screen_show();
void screen_close(); // back to the normal screen, for print and read_line

// ---- Your own graphics ----
// A tile is a square of 16 x 16 pixels, made of two characters next to each
// other. 40 x 25 of them fill the screen. Use numbers from 128 up to keep the
// normal letters.

#define TILE_SIZE 16
#define TILES_WIDTH 40
#define TILES_HEIGHT 25

// Change how characters number and number + 1 look. The picture is 16 rows of 16
// letters in one long text, where # is a pixel in the color and anything else is
// the background.
void make_tile(uint8_t number, const char* picture);
void draw_tile(int column, int row, uint8_t number, enum Color color, enum Color background);

// Change one character of 8 x 16 pixels. Each byte is a row, left pixel first.
void make_char(uint8_t character, const uint8_t rows[16]);

// ---- Keys ----
// Keys are their character without shift, like 'a', ' ' or '\n', and these:

enum Key {
    KEY_ESCAPE = 27,
    KEY_UP = 128,
    KEY_DOWN = 129,
    KEY_LEFT = 130,
    KEY_RIGHT = 131,
    KEY_SHIFT = 132,
    KEY_CTRL = 133,
};

int next_key(); // the next one that was pressed, or 0. Doesn't wait.
bool is_key_down(int key); // right now

// ---- Other ----

// Play a tone, in Hz, while the game continues.
void beep(int frequency, int milliseconds);

// From 0 up to below the limit.
int random_number(int limit);
