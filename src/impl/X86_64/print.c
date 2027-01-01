#include "print.h"
#include "port.h"
#include "tasks.h"

const static size_t NUM_COLS = 80;
const static size_t NUM_ROWS = 25;

struct Char {
    uint8_t character;
    uint8_t color;
};

#define TEXT_SCREEN ((struct Char*) 0xb8000)

struct Char* buffer = TEXT_SCREEN;
size_t col = 0;
size_t row = 0;
static uint8_t first_color = PRINT_COLOR_WHITE | PRINT_COLOR_BLACK << 4;

// Every task has its own color.
static uint8_t* get_color() {
    return tasks_current() != NULL ? &tasks_current()->color : &first_color;
}

void clear_row(size_t row) {
    struct Char empty = (struct Char) {
        character: ' ',
        color: *get_color(),
    };

    for (size_t col = 0; col < NUM_COLS; col++) {
        buffer[col + NUM_COLS * row] = empty;
    }
}

// move the blinking cursor to where the next character will go
static void update_cursor() {
    size_t position = col + NUM_COLS * row;

    if (buffer != TEXT_SCREEN) {
        return; // whoever shows it also shows the cursor
    }
    port_write(0x3D4, 0x0F);
    port_write(0x3D5, position & 0xFF);
    port_write(0x3D4, 0x0E);
    port_write(0x3D5, (position >> 8) & 0xFF);
}

void print_move(uint16_t* memory) {
    struct Char* old = buffer;

    buffer = memory != NULL ? (struct Char*) memory : TEXT_SCREEN;
    for (size_t i = 0; i < NUM_COLS * NUM_ROWS; i++) {
        buffer[i] = old[i];
    }
    update_cursor();
}

const uint16_t* print_get_cells() {
    return (const uint16_t*) buffer;
}

int print_get_cursor() {
    return col + NUM_COLS * row;
}

void print_clear() {
    for (size_t i = 0; i < NUM_ROWS; i++) {
        clear_row(i);
    }

    col = 0;
    row = 0;
    update_cursor();
}

void print_newline() {
    col = 0;

    if (row < NUM_ROWS - 1) {
        row++;
        update_cursor();
        return;
    }

    for (size_t row = 1; row < NUM_ROWS; row++) {
        for (size_t col = 0; col < NUM_COLS; col++) {
            struct Char character = buffer[col + NUM_COLS * row];
            buffer[col + NUM_COLS * (row - 1)] = character;
        }
    }

    clear_row(NUM_ROWS - 1);
    update_cursor();
}

void print_char(char character) {
    if (character == '\n') {
        print_newline();
        return;
    }

    buffer[col + NUM_COLS * row] = (struct Char) {
        character: (uint8_t) character,
        color: *get_color(),
    };

    col++;

    if (col == NUM_COLS) {
        print_newline();
    } else {
        update_cursor();
    }
}

void print_erase_line() {
    clear_row(row);
    col = 0;
    update_cursor();
}

void print_start_line() {
    if (col > 0) {
        print_newline();
    }
}

void print_backspace() {
    if (col > 0) {
        col--;
    } else if (row > 0) {
        row--;
        col = NUM_COLS - 1;
    } else {
        return;
    }

    buffer[col + NUM_COLS * row] = (struct Char) {
        character: ' ',
        color: *get_color(),
    };

    update_cursor();
}

void print_str(const char* str) {
    for (size_t i = 0; 1; i++) {
        char character = (uint8_t) str[i];

        if (character == '\0') {
            return;
        }

        print_char(character);
    }
}

void print_number(uint64_t number) {
    char digits[21];
    size_t position = sizeof(digits) - 1;

    digits[position] = '\0';
    do {
        digits[--position] = '0' + number % 10;
        number /= 10;
    } while (number > 0);

    print_str(digits + position);
}

void print_set_color(uint8_t foreground, uint8_t background) {
    *get_color() = foreground + (background << 4);
}
