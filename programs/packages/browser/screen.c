#include "screen.h"

// Folf-OS has no bigger windows
#define MAX_COLUMNS 160
#define MAX_ROWS 64

int columns;
int rows;
static uint16_t cells[MAX_COLUMNS * MAX_ROWS];

bool start_screen() {
    return screen_get_size(&columns, &rows) && columns <= MAX_COLUMNS && rows <= MAX_ROWS;
}

int page_rows() {
    int left = rows - TOP_ROWS - 1;

    return left > 1 ? left : 1;
}

void put_char(int column, int row, uint8_t character, enum Color color, enum Color background) {
    if (column >= 0 && column < columns && row >= 0 && row < rows) {
        cells[row * columns + column] = character | color << 8 | background << 12;
    }
}

void fill_row(int row, enum Color color, enum Color background) {
    for (int column = 0; column < columns; column++) {
        put_char(column, row, ' ', color, background);
    }
}

int put_text(int column, int end, int row, const char* text, enum Color color, enum Color background) {
    for (; *text != '\0' && column < end; text++) {
        put_char(column++, row, *text, color, background);
    }
    return column;
}

void show_screen(int cursor_column, int cursor_row) {
    screen_show_cells(cells, columns, rows, cursor_row < 0 ? -1 : cursor_row * columns + cursor_column);
}
