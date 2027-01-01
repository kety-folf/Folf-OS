#include "game.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

static uint16_t cells[SCREEN_WIDTH * SCREEN_HEIGHT];

void draw_char(int x, int y, uint8_t character, enum Color color, enum Color background) {
    if (x >= 0 && x < SCREEN_WIDTH && y >= 0 && y < SCREEN_HEIGHT) {
        cells[y * SCREEN_WIDTH + x] = character | color << 8 | background << 12;
    }
}

void draw_clear(enum Color background) {
    for (int i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; i++) {
        cells[i] = ' ' | WHITE << 8 | background << 12;
    }
}

void draw_text(int x, int y, const char* text, enum Color color, enum Color background) {
    for (; *text != '\0'; text++) {
        draw_char(x++, y, *text, color, background);
    }
}

void draw_number(int x, int y, int64_t number, enum Color color, enum Color background) {
    char digits[21];
    size_t position = sizeof(digits);
    uint64_t left = number < 0 ? -(uint64_t) number : (uint64_t) number;

    digits[--position] = '\0';
    do {
        digits[--position] = '0' + left % 10;
        left /= 10;
    } while (left > 0);
    if (number < 0) {
        draw_char(x++, y, '-', color, background);
    }
    draw_text(x, y, digits + position, color, background);
}

bool screen_show() {
    return system_call(15, (uint64_t) cells, 0, 0) == 0;
}

void screen_close() {
    system_call(15, 0, 0, 0);
}

void make_char(uint8_t character, const uint8_t rows[16]) {
    system_call(16, character, 1, (uint64_t) rows);
}

void make_tile(uint8_t number, const char* picture) {
    uint8_t rows[2][TILE_SIZE] = { 0 };

    for (int i = 0; i < TILE_SIZE * TILE_SIZE && picture[i] != '\0'; i++) {
        int x = i % TILE_SIZE;

        if (picture[i] == '#') {
            rows[x / 8][i / TILE_SIZE] |= 0x80 >> (x % 8);
        }
    }
    make_char(number, rows[0]);
    make_char(number + 1, rows[1]);
}

void draw_tile(int column, int row, uint8_t number, enum Color color, enum Color background) {
    draw_char(2 * column, row, number, color, background);
    draw_char(2 * column + 1, row, number + 1, color, background);
}

int next_key() {
    int64_t key = system_call(17, 0, 0, 0);
    return key > 0 ? key : 0;
}

bool is_key_down(int key) {
    return system_call(18, key, 0, 0) == 1;
}

void beep(int frequency, int milliseconds) {
    system_call(19, frequency, milliseconds, 0);
}

int random_number(int limit) {
    static uint64_t random = 0;

    // the time differs a little each time, which makes it hard to predict
    random = (random + time_ms()) * 6364136223846793005 + 1442695040888963407;
    return limit > 0 ? (random >> 33) % limit : 0;
}
