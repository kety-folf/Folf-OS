#include "input.h"
#include "console.h"
#include "keyboard.h"
#include "print.h"
#include "tasks.h"
#include "timer.h"

#include <stdbool.h>
#include <stdint.h>

#define QUIET_TIME 50 // ms without printing before the prompt comes back

void input_make_room() {
    struct Input* input = &console_current()->input;

    if (input->prompt == NULL) {
        return;
    }

    if (!input->is_covered) {
        print_erase_line();
        input->is_covered = true;
    }
    input->covered_time = timer_ms();
}

static void show_again(struct Input* input) {
    input->is_covered = false;
    print_start_line();
    input->prompt();
    input->start_column = console_current()->column;
    for (size_t i = 0; i < input->length; i++) {
        print_char(input->typed[i]);
    }
}

void input_idle() {
    struct Input* input = &console_current()->input;

    if (input->is_covered && timer_ms() - input->covered_time >= QUIET_TIME) {
        show_again(input);
    }
}

static void read_line(char* line, size_t size, bool is_hidden) {
    struct Input* input = &console_current()->input;
    size_t length = 0;

    input->typed = line;
    input->length = 0;
    input->start_column = console_current()->column;
    while (1) {
        char character = keyboard_read_char();

        if (input->is_covered) {
            show_again(input);
        }

        if (console_current()->is_closing) {
            line[0] = '\0';
            return;
        }
        if (character == '\n') {
            print_newline();
            line[length] = '\0';
            return;
        }

        if (character == '\b') {
            if (length > 0) {
                print_backspace();
                length--;
            }
        } else if (character >= ' ' && length < size - 1) {
            print_char(is_hidden ? '*' : character);
            line[length++] = character;
        }
        input->length = length;
    }
}

size_t input_read_text(char* text, size_t size, bool is_shown) {
    size_t length = 0;

    while (true) {
        char character = keyboard_read_char();

        if (tasks_is_interrupted()) {
            return 0;
        }
        if (character == KEY_END_OF_INPUT) {
            return length;
        }
        if (character == '\b') {
            if (length > 0) {
                length--;
                if (is_shown) {
                    print_backspace();
                }
            }
        } else if ((character >= ' ' && length < size - 1) || character == '\n') {
            text[length++] = character;
            if (is_shown) {
                print_char(character);
            }
            if (character == '\n') {
                return length;
            }
        }
    }
}

void input_read_line(char* line, size_t size) {
    read_line(line, size, false);
}

void input_read_password(char* line, size_t size) {
    read_line(line, size, true);
}

void input_read_command(char* line, size_t size, void (*print_prompt)()) {
    print_prompt();
    console_current()->input.prompt = print_prompt;
    read_line(line, size, false);
    console_current()->input.prompt = NULL;
}

bool input_wait_for_key(uint64_t time) {
    uint64_t start = timer_ms();

    while (timer_ms() - start < time) {
        if (keyboard_has_typed()) {
            return true;
        }
        timer_rest();
    }
    return false;
}
