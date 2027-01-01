#include "app_screen.h"
#include "console.h"
#include "keyboard.h"
#include "open_files.h"
#include "print.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

static uint32_t get_size() {
    const struct Console* console = console_current();

    return console->columns | console->rows << 16;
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
    while (task != tasks_foreground()) {
        if (task->is_stop_wanted) {
            return 0;
        }
        timer_rest();
    }

    struct Console* console = console_current();
    const uint16_t* cells = (const uint16_t*) address;
    int count = console->columns * console->rows;

    task->wants_all_keys = true;
    task->screen_size = get_size();
    if (size != task->screen_size) {
        return task->screen_size;
    }
    for (int i = 0; i < count; i++) {
        console->cells[i / console->columns * console->stride + i % console->columns] = cells[i];
    }
    if (cursor < 0 || cursor >= count) {
        cursor = count - console->columns;
    }
    print_move_cursor(cursor % console->columns, cursor / console->columns);
    return size;
}

int64_t app_screen_read_key() {
    struct Task* task = tasks_current();
    bool was_hidden = false;

    task->wants_all_keys = true;
    while (!task->is_stop_wanted) {
        if (task != tasks_foreground()) {
            was_hidden = true; // something else may be on the screen now
        } else if (was_hidden || (task->screen_size != 0 && task->screen_size != get_size())) {
            return KEY_CHANGED;
        } else if (keyboard_has_typed()) {
            return (uint8_t) keyboard_read_char();
        }
        timer_rest();
    }
    return KEY_STOP;
}
