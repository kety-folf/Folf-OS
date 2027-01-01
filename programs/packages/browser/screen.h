#pragma once

#include "app.h"

// The window of the browser: two rows at the top, the page, and a row at the
// bottom. Nothing is visible until show_screen.

#define TOP_ROWS 2

extern int columns;
extern int rows;

bool start_screen(); // get the size. False if this Folf-OS can't do this.
int page_rows(); // how many are for the page

void fill_row(int row, enum Color color, enum Color background);
void put_char(int column, int row, uint8_t character, enum Color color, enum Color background);

// Write text, up to but not including the column end. Returns where it ended.
int put_text(int column, int end, int row, const char* text, enum Color color, enum Color background);

void show_screen(int cursor_column, int cursor_row); // or -1, -1 for none
