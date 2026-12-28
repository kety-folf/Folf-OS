#include "input.h"
#include "keyboard.h"
#include "print.h"

void input_read_line(char* line, size_t size) {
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
            print_char(character);
            line[length++] = character;
        }
    }
}
