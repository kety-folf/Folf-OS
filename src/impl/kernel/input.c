#include "input.h"
#include "keyboard.h"
#include "print.h"

#include <stdbool.h>

static void read_line(char* line, size_t size, bool is_hidden) {
    size_t length = 0;

    while (1) {
        char character = keyboard_read_char();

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
    }
}

void input_read_line(char* line, size_t size) {
    read_line(line, size, false);
}

void input_read_password(char* line, size_t size) {
    read_line(line, size, true);
}
