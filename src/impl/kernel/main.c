#include "print.h"
#include "interrupts.h"
#include "keyboard.h"

void kernel_main() {
    print_clear();
    print_set_color(PRINT_COLOR_YELLOW, PRINT_COLOR_BLACK);
    print_str("Welcome to the Furry OS 64bit kernel\n");

    interrupts_init();
    keyboard_init();

    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    print_str("> ");

    // how many characters are on this line, so backspace can't erase the prompt
    size_t length = 0;

    while (1) {
        char character = keyboard_read_char();

        if (character == '\n') {
            print_str("\n> ");
            length = 0;
        } else if (character == '\b') {
            if (length > 0) {
                print_backspace();
                length--;
            }
        } else if (character >= ' ') { // ignores Escape and Tab for now
            print_char(character);
            length++;
        }
    }
}
