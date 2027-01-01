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

// Ask for clicks from now on. Returns where the last one was: column | row << 16
int64_t app_screen_click();

// Put pixels (0xRRGGBB) on top of a part of the text. Place is column | row << 16,
// and size is columns | rows << 16, in cells of 8 x 16 pixels. Size 0 removes
// them. They disappear when the window gets another size.
int64_t app_screen_show_pixels(uint64_t address, uint64_t place, uint64_t size);

// Call when a program ends.
void app_screen_end();
