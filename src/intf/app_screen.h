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
// KEY_CHANGED means that the picture must be shown again.
int64_t app_screen_read_key();
