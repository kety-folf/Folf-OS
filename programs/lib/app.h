#pragma once

#include "folf.h"
#include "keys.h"

// For programs that use their whole window, and for the web. Older versions of
// Folf-OS can't do this; there, screen_get_size returns false.

// The window can get another size at any moment. Then read_any_key returns
// KEY_CHANGED.
bool screen_get_size(int* columns, int* rows);

// Show a whole window: one cell for each place, row after row. A cell is a
// character | color << 8 | background << 12. Only use the first 8 colors as
// background. The cursor is the number of a cell, or -1 for none.
// False if the window has another size now.
bool screen_show_cells(const uint16_t* cells, int columns, int rows, int cursor);

int read_any_key(); // waits for one

// What the web server answered. The kernel fills this in, so don't change it.
struct WebAnswer {
    uint32_t room;
    uint32_t size; // how much arrived
    uint32_t is_cut; // there was more than that
    char address[1400]; // where it came from in the end
    char type[100]; // like "text/html; charset=utf-8", or empty
    char problem[100]; // what went wrong, or empty
};

// Get something from the web, like "https://example.com/". False if that didn't
// work. Esc stops it.
bool web_get(const char* address, void* data, uint32_t room, struct WebAnswer* answer);
