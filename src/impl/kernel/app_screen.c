#include "app_screen.h"
#include "console.h"
#include "keyboard.h"
#include "open_files.h"
#include "print.h"
#include "program.h"
#include "canvas.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

// Programs for Folf-OS only have room for this much. In a bigger window, the rest
// stays black.
#define APP_MAX_COLUMNS 160
#define APP_MAX_ROWS 64

#define MAX_WAIT (24 * 60 * 60 * 1000) // a day

static uint32_t get_size() {
    const struct Console* console = console_current();
    int columns = console->columns < APP_MAX_COLUMNS ? console->columns : APP_MAX_COLUMNS;
    int rows = console->rows < APP_MAX_ROWS ? console->rows : APP_MAX_ROWS;

    return columns | rows << 16;
}

int64_t app_screen_size() {
    tasks_current()->wants_all_keys = true;
    return get_size();
}

int64_t app_screen_show(uint64_t address, uint64_t size, int64_t cursor) {
    struct Task* task = tasks_current();

    if (!user_memory_check(address, (size & 0xFFFF) * (size >> 16 & 0xFFFF) * sizeof(uint16_t), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    while (!program_take_foreground()) {
        if (task->is_stop_wanted) {
            return 0;
        }
        timer_rest();
    }

    struct Console* console = console_current();
    const uint16_t* cells = (const uint16_t*) address;
    int columns = get_size() & 0xFFFF;
    int rows = get_size() >> 16;

    task->wants_all_keys = true;
    task->screen_size = get_size();
    console->had_game = true; // it clears the screen, so there is nothing left to read
    if (size != task->screen_size) {
        return task->screen_size;
    }
    for (int row = 0; row < console->rows; row++) {
        for (int column = 0; column < console->columns; column++) {
            console->cells[row * console->stride + column] = row < rows && column < columns ? cells[row * columns + column] : ' ';
        }
    }
    task->hides_cursor = cursor < 0;
    if (cursor < 0 || cursor >= columns * rows) {
        cursor = (rows - 1) * columns;
    }
    print_move_cursor(cursor % columns, cursor / columns);
    return size;
}

static int64_t read_key(uint64_t end) {
    struct Task* task = tasks_current();
    bool was_hidden = false;

    task->wants_all_keys = true;
    while (!task->is_stop_wanted) {
        tasks_wait_if_paused();
        was_hidden |= task->was_paused;
        task->was_paused = false;
        if (!program_take_foreground()) {
            was_hidden = true; // something else may be on the screen now
        } else if (was_hidden || (task->screen_size != 0 && task->screen_size != get_size())) {
            return KEY_CHANGED;
        } else if (console_current()->is_click_waiting) {
            uint64_t click = console_current()->click;

            console_current()->is_click_waiting = false;
            return click & CLICK_DROP ? KEY_DROP : click & CLICK_HELD ? KEY_HELD : KEY_CLICK;
        } else if (task->wants_held && console_current()->is_release_waiting) {
            console_current()->is_release_waiting = false;
            return KEY_LET_GO;
        } else if (task->wants_to_close && console_current()->is_close_waiting) {
            console_current()->is_close_waiting = false;
            return KEY_ASK_CLOSE;
        } else if (task->wants_wheel && console_current()->turned != 0) {
            bool is_down = console_current()->turned > 0;

            console_current()->turned -= is_down ? 1 : -1;
            return is_down ? KEY_WHEEL_DOWN : KEY_WHEEL_UP;
        } else if (keyboard_has_typed()) {
            return (uint8_t) keyboard_read_char();
        }
        if (timer_ms() >= end) {
            return 0;
        }
        timer_rest();
    }
    return KEY_STOP;
}

int64_t app_screen_read_key() {
    return read_key(UINT64_MAX);
}

int64_t app_screen_read_key_within(uint64_t ms) {
    return read_key(timer_ms() + (ms < MAX_WAIT ? ms : MAX_WAIT));
}

int64_t app_screen_click() {
    tasks_current()->wants_clicks = true;
    return console_current()->click;
}

int64_t app_screen_ask_for(uint64_t what) {
    struct Task* task = tasks_current();

    if (what & ~(uint64_t) (ASK_RIGHT_CLICKS | ASK_CONTROL_KEYS | ASK_WHEEL | ASK_DROPS | ASK_HELD | ASK_CLOSE)) {
        return PROBLEM_BAD_CALL;
    }
    task->wants_right_clicks = what & ASK_RIGHT_CLICKS;
    task->wants_control_keys = what & ASK_CONTROL_KEYS;
    task->wants_stop_keys = what & ASK_CONTROL_KEYS;
    console_current()->turned = task->wants_wheel ? console_current()->turned : 0;
    task->wants_wheel = what & ASK_WHEEL;
    task->wants_drops = what & ASK_DROPS;
    task->wants_held = what & ASK_HELD;
    console_current()->is_close_waiting &= task->wants_to_close;
    task->wants_to_close = what & ASK_CLOSE;
    return 0;
}

int64_t app_screen_show_pixels(uint64_t address, uint64_t place, uint64_t size) {
    struct Task* task = tasks_current();
    struct Console* console = console_current();
    struct ConsoleBox box = { place & 0xFFFF, place >> 16 & 0xFFFF, size & 0xFFFF, size >> 16 & 0xFFFF };

    if (console == console_main()) {
        return PROBLEM_NO_DESKTOP; // there are no pixels in text mode
    }
    if (!user_memory_check(address, (uint64_t) box.columns * FONT_WIDTH * box.rows * FONT_HEIGHT * sizeof(uint32_t), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    while (!program_take_foreground()) {
        if (task->is_stop_wanted) {
            return 0;
        }
        timer_rest();
    }

    if (box.columns == 0 || box.rows == 0) {
        console_remove_pixels(console);
        return 0;
    }
    // the window may have another size since the program asked
    if (box.column + box.columns > console->columns || box.row + box.rows > console->rows) {
        return PROBLEM_BAD_CALL;
    }
    return console_show_pixels(&box, (const uint32_t*) address) ? 0 : PROBLEM_NO_MEMORY;
}

void app_screen_end() {
    if (console_current()->pixels_owner == tasks_current()) {
        console_remove_pixels(console_current());
        console_current()->pixels_owner = NULL;
    }
}
