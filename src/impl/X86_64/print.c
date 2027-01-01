#include "print.h"
#include "console.h"
#include "port.h"
#include "streams.h"
#include "tasks.h"

static uint8_t first_color = PRINT_COLOR_WHITE | PRINT_COLOR_BLACK << 4;

// Every task has its own color.
static uint8_t* get_color() {
    return tasks_current() != NULL ? &tasks_current()->color : &first_color;
}

// Commands like "ls > list.txt" print somewhere else. True if that was done. Without
// text, it is something that only makes sense on the screen.
static bool print_elsewhere(const char* text, size_t length) {
    struct Task* task = tasks_current();

    if (task == NULL || task->command_output == NULL || console_is_crashing()) {
        return false;
    }
    stream_write(task->command_output, (const uint8_t*) text, length, true);
    return true;
}

static uint16_t make_cell(char character) {
    return (uint8_t) character | *get_color() << 8;
}

static void clear_row(struct Console* console, int row) {
    uint16_t empty = make_cell(' ');

    // also what is too wide to be visible
    for (int column = 0; column < console->stride; column++) {
        console->cells[column + console->stride * row] = empty;
    }
}

// Move the blinking cursor to where the next character will go. In graphics
// mode, whoever shows the text also shows the cursor.
static void update_cursor(const struct Console* console) {
    int position = console->column + console->stride * console->row;

    if (console->cells == console->memory) {
        return;
    }
    port_write(0x3D4, 0x0F);
    port_write(0x3D5, position & 0xFF);
    port_write(0x3D4, 0x0E);
    port_write(0x3D5, (position >> 8) & 0xFF);
}

void print_show_cursor() {
    update_cursor(console_main());
}

void print_move_cursor(int column, int row) {
    struct Console* console = console_current();

    console->column = column;
    console->row = row;
    update_cursor(console);
}

void print_clear() {
    struct Console* console = console_current();

    if (print_elsewhere("", 0)) {
        return;
    }

    for (int row = 0; row < console->rows; row++) {
        clear_row(console, row);
    }
    console->column = 0;
    console->row = 0;
    update_cursor(console);
}

void print_newline() {
    struct Console* console = console_current();

    if (print_elsewhere("\n", 1)) {
        return;
    }

    console->column = 0;
    if (console->row < console->rows - 1) {
        console->row++;
    } else {
        for (int i = 0; i < console->stride * (console->rows - 1); i++) {
            console->cells[i] = console->cells[i + console->stride];
        }
        clear_row(console, console->rows - 1);
    }
    update_cursor(console);
}

void print_char(char character) {
    struct Console* console = console_current();

    if (print_elsewhere(&character, 1)) {
        return;
    }

    if (character == '\n') {
        print_newline();
        return;
    }

    console->cells[console->column + console->stride * console->row] = make_cell(character);
    console->column++;
    if (console->column == console->columns) {
        print_newline();
    } else {
        update_cursor(console);
    }
}

void print_erase_line() {
    struct Console* console = console_current();

    clear_row(console, console->row);
    console->column = 0;
    update_cursor(console);
}

void print_start_line() {
    if (!print_elsewhere("", 0) && console_current()->column > 0) {
        print_newline();
    }
}

void print_backspace() {
    struct Console* console = console_current();

    if (console->column > 0) {
        console->column--;
    } else if (console->row > 0) {
        console->row--;
        console->column = console->columns - 1;
    } else {
        return;
    }

    console->cells[console->column + console->stride * console->row] = make_cell(' ');
    update_cursor(console);
}

void print_str(const char* str) {
    for (size_t i = 0; str[i] != '\0'; i++) {
        print_char(str[i]);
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
