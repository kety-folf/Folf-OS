#pragma once

#include <stdint.h>

// For programs that use their whole window for text, like a web browser. Unlike
// a game, they use as many rows and columns as there are.

// Sizes are columns | rows << 16.
int64_t app_screen_size();

// Show a cell for every place of the window: character | color << 8 |
// background << 12. The cursor is the number of a cell, or -1 to put it out of
// the way. Returns the size now. If that isn't the size of the picture, nothing
// was shown. Waits while the program is in the background.
int64_t app_screen_show(uint64_t address, uint64_t size, int64_t cursor);

// Wait for a key, including those that don't type anything (see keyboard.h).
// KEY_CHANGED means that the picture must be shown again, and KEY_CLICK that
// app_screen_click says where.
int64_t app_screen_read_key();

// The same, but 0 if there is none for this long.
int64_t app_screen_read_key_within(uint64_t ms);

// Ask for clicks from now on. Returns where the last one was: column | row << 16, and
// what kind it was. Programs know these numbers, so they must not change.
#define CLICK_RIGHT (1ull << 32) // only after asking for them
#define CLICK_DOUBLE (1ull << 33) // the second one of a double click
#define CLICK_HELD (1ull << 34) // it isn't a new click: the button is still down
#define CLICK_DROP (1ull << 35) // files were dropped here
#define CLICK_ON_DESKTOP (1ull << 36) // or there, and they are from this window
int64_t app_screen_click();

// Ask for more than the normal keys and clicks, until the program ends. These numbers
// must not change either.
#define ASK_RIGHT_CLICKS 1
#define ASK_CONTROL_KEYS 2 // Ctrl+A is 1, and so on. Ctrl+C no longer stops the program.
#define ASK_WHEEL 4 // KEY_WHEEL_UP and DOWN. Otherwise, the wheel types arrows.
#define ASK_DROPS 8
#define ASK_HELD 16 // KEY_HELD and KEY_LET_GO
#define ASK_CLOSE 32 // KEY_ASK_CLOSE, instead of just closing the window
int64_t app_screen_ask_for(uint64_t what);

// Put pixels (0xRRGGBB) on top of a part of the text. Place is column | row << 16,
// and size is columns | rows << 16, in cells of 8 x 16 pixels. Size 0 removes
// them. They disappear when the window gets another size.
int64_t app_screen_show_pixels(uint64_t address, uint64_t place, uint64_t size);

// Call when a program ends.
void app_screen_end();
