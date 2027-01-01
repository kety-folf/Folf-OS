#pragma once

#include <stdint.h>
#include <stddef.h>

enum {
    PRINT_COLOR_BLACK = 0,
	PRINT_COLOR_BLUE = 1,
	PRINT_COLOR_GREEN = 2,
	PRINT_COLOR_CYAN = 3,
	PRINT_COLOR_RED = 4,
	PRINT_COLOR_MAGENTA = 5,
	PRINT_COLOR_BROWN = 6,
	PRINT_COLOR_LIGHT_GRAY = 7,
	PRINT_COLOR_DARK_GRAY = 8,
	PRINT_COLOR_LIGHT_BLUE = 9,
	PRINT_COLOR_LIGHT_GREEN = 10,
	PRINT_COLOR_LIGHT_CYAN = 11,
	PRINT_COLOR_LIGHT_RED = 12,
	PRINT_COLOR_PINK = 13,
	PRINT_COLOR_YELLOW = 14,
	PRINT_COLOR_WHITE = 15,
};

// Move the whole screen to other memory, 80 x 25 cells like in vga.h, and use
// that from now on. NULL is the real text screen.
void print_move(uint16_t* memory);
const uint16_t* print_get_cells();
int print_get_cursor(); // the number of the cell

void print_clear();
void print_char(char character);
void print_str(const char* string);
void print_number(uint64_t number);
void print_set_color(uint8_t foreground, uint8_t background);
void print_newline();
void print_erase_line(); // and go back to its start
void print_start_line(); // only if not already at the start of one
void print_backspace();