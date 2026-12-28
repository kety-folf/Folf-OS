#include "input.h"
#include "keyboard.h"
#include "print.h"
#include "timer.h"

#include <stdbool.h>
#include <stdint.h>

#define QUIET_TIME 50 // ms without printing before the prompt comes back

// The command being typed. There is only one, since only the shell asks for
// commands.
static void (*prompt)() = NULL; // NULL if there is none
static const char* typed;
static size_t typed_length;
static bool is_covered = false; // by something from the background
static uint64_t covered_time;

void input_make_room() {
    if (prompt == NULL) {
        return;
    }

    if (!is_covered) {
        print_erase_line();
        is_covered = true;
    }
    covered_time = timer_ms();
}

static void show_again() {
    is_covered = false;
    print_start_line();
    prompt();
    for (size_t i = 0; i < typed_length; i++) {
        print_char(typed[i]);
    }
}

void input_idle() {
    if (is_covered && timer_ms() - covered_time >= QUIET_TIME) {
        show_again();
    }
}

static void read_line(char* line, size_t size, bool is_hidden) {
    size_t length = 0;

    typed = line;
    typed_length = 0;
    while (1) {
        char character = keyboard_read_char();

        if (is_covered) {
            show_again();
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
        typed_length = length;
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
    prompt = print_prompt;
    read_line(line, size, false);
    prompt = NULL;
}
