#include "linux_calls.h"
#include "console.h"
#include "input.h"
#include "keyboard.h"
#include "print.h"
#include "string.h"
#include "tasks.h"
#include "user_memory.h"

#define LETTERS_PER_TURN 1024
#define TAB_SIZE 8
#define KEY_ESCAPE 27
#define NORMAL_COLOR (PRINT_COLOR_WHITE | PRINT_COLOR_BLACK << 4)

// Settings
#define LOCAL_SIGNALS 01
#define LOCAL_LINES 02 // give whole lines, which can be corrected first
#define LOCAL_ECHO 010
#define CHARACTER_MINIMUM 6 // in the list of characters: how many keys to wait for

static struct LinuxInput* get_input() {
    return tasks_current()->linux_program->input;
}

void linux_terminal_init(struct LinuxTerminal* terminal) {
    static const uint8_t characters[19] = { 3, 28, 8, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22 };

    terminal->input_flags = 02400; // Enter is a new line, and Ctrl+S waits
    terminal->output_flags = 05;
    terminal->control_flags = 0277;
    terminal->local_flags = LOCAL_SIGNALS | LOCAL_LINES | LOCAL_ECHO | 0100020; // and two that don't matter here
    memcpy(terminal->characters, characters, sizeof(characters));
}

// ---- Writing ----

static uint8_t get_color(int number) {
    // the same 8 colors, in the order of Linux
    static const uint8_t colors[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

    return colors[number];
}

static void set_color(const int* numbers, int count) {
    uint8_t* color = &tasks_current()->color;

    for (int i = 0; i < count; i++) {
        int number = numbers[i];

        if (number == 0) {
            *color = NORMAL_COLOR;
        } else if (number == 1) {
            *color |= 8;
        } else if (number == 7) {
            *color = *color >> 4 | *color << 4;
        } else if (number >= 30 && number <= 37) {
            *color = (*color & 0xF8) | get_color(number - 30);
        } else if (number == 39) {
            *color = (*color & 0xF0) | (NORMAL_COLOR & 0x0F);
        } else if (number >= 40 && number <= 47) {
            *color = (*color & 0x0F) | get_color(number - 40) << 4;
        } else if (number == 49) {
            *color &= 0x0F;
        } else if (number >= 90 && number <= 97) {
            *color = (*color & 0xF0) | 8 | get_color(number - 90);
        } else if (number == 38 || number == 48) {
            return; // one of 256 colors or more
        }
    }
}

// Do a command like "[1;32m". Most are ignored.
static void run_escape(const char* text, uint32_t length) {
    const struct Console* console = console_current();
    int numbers[8] = { 0 };
    int count = 1;

    for (uint32_t i = 1; i < length - 1; i++) {
        if (text[i] >= '0' && text[i] <= '9' && numbers[count - 1] < 1000) {
            numbers[count - 1] = numbers[count - 1] * 10 + text[i] - '0';
        } else if (text[i] == ';' && count < 8) {
            count++;
        }
    }

    char command = text[length - 1];
    if (command == 'm') {
        set_color(numbers, count);
    } else if (command == 'H') {
        int row = numbers[0] > 0 ? numbers[0] - 1 : 0;
        int column = numbers[1] > 0 ? numbers[1] - 1 : 0;
        print_move_cursor(column < console->columns ? column : console->columns - 1, row < console->rows ? row : console->rows - 1);
    } else if (command == 'J' && numbers[0] == 2) {
        int column = console->column;
        int row = console->row;
        print_clear();
        print_move_cursor(column, row);
    }
}

// True if this character belongs to a command, which starts with Escape.
static bool take_escape(struct LinuxInput* input, uint8_t character) {
    if (character == KEY_ESCAPE) {
        input->escape_length = 1;
        return true;
    }
    if (input->escape_length == 0) {
        return false;
    }

    // the first one isn't kept, only counted
    uint32_t length = input->escape_length++;
    input->escape[length - 1] = character;
    if (length == 1 && character != '[') {
        input->escape_length = 0; // a short one
    } else if (length > 1 && character >= '@' && character <= '~') {
        run_escape(input->escape, length);
        input->escape_length = 0;
    } else if (length == sizeof(input->escape)) {
        input->escape_length = 0; // too long
    }
    return true;
}

static void write_character(uint8_t character) {
    const struct Console* console = console_current();

    if (take_escape(get_input(), character)) {
        return;
    }
    if (character == '\n' || (character >= ' ' && character < 127)) {
        print_char(character);
    } else if (character == '\r') {
        print_move_cursor(0, console->row);
    } else if (character == '\b' && console->column > 0) {
        print_move_cursor(console->column - 1, console->row);
    } else if (character == '\t') {
        do {
            print_char(' ');
        } while (console->column % TAB_SIZE != 0);
    } else if (character >= 0xC0) {
        print_char('?'); // the first byte of a letter that we don't have
    }
}

int64_t linux_terminal_write(const uint8_t* data, uint64_t size) {
    for (uint64_t i = 0; i < size && !tasks_current()->is_stop_wanted; i++) {
        if (i % LETTERS_PER_TURN == LETTERS_PER_TURN - 1) {
            tasks_yield();
        }
        if (i % LETTERS_PER_TURN == 0 && !tasks_is_foreground()) {
            input_make_room();
        }
        write_character(data[i]);
    }

    return size;
}

// ---- Reading ----

static void add(const char* text) {
    struct LinuxInput* input = get_input();

    while (*text != '\0' && input->typed_end < LINUX_LINE_SIZE) {
        input->typed[input->typed_end++] = *text++;
    }
}

// Keys without a character are several characters on Linux.
static void add_key(uint8_t key) {
    char text[2] = { key, '\0' };

    switch (key) {
        case KEY_UP: add("\x1B[A"); break;
        case KEY_DOWN: add("\x1B[B"); break;
        case KEY_RIGHT: add("\x1B[C"); break;
        case KEY_LEFT: add("\x1B[D"); break;
        case KEY_HOME: add("\x1B[H"); break;
        case KEY_END: add("\x1B[F"); break;
        case KEY_PAGE_UP: add("\x1B[5~"); break;
        case KEY_PAGE_DOWN: add("\x1B[6~"); break;
        case KEY_DELETE: add("\x1B[3~"); break;
        case KEY_BACK_TAB: add("\x1B[Z"); break;
        default:
            if (key < 128) {
                add(text);
            }
    }
}

static void read_keys() {
    struct LinuxTerminal* terminal = &get_input()->terminal;

    if (terminal->characters[CHARACTER_MINIMUM] == 0 && !keyboard_has_typed()) {
        return; // the program doesn't want to wait
    }

    do {
        uint8_t key = keyboard_read_char();

        if (tasks_is_interrupted()) {
            return;
        }
        add_key(key);
        if ((terminal->local_flags & LOCAL_ECHO) && (key == '\n' || (key >= ' ' && key < 127))) {
            print_char(key);
        }
    } while (keyboard_has_typed() && get_input()->typed_end < LINUX_LINE_SIZE - 8);
}

bool linux_terminal_has_keys() {
    return get_input()->typed_start != get_input()->typed_end || (tasks_is_foreground() && keyboard_has_typed());
}

int64_t linux_terminal_read(uint8_t* data, uint64_t size) {
    struct LinuxInput* input = get_input();

    tasks_current()->wants_all_keys = !(input->terminal.local_flags & LOCAL_LINES);
    if (input->typed_start == input->typed_end) {
        input->typed_start = 0;
        input->typed_end = 0;
        if (input->terminal.local_flags & LOCAL_LINES) {
            bool is_shown = input->terminal.local_flags & LOCAL_ECHO;
            input->typed_end = input_read_text(input->typed, LINUX_LINE_SIZE, is_shown);
        } else {
            read_keys();
        }
    }

    uint64_t length = input->typed_end - input->typed_start;
    if (length > size) {
        length = size;
    }
    memcpy(data, input->typed + input->typed_start, length);
    input->typed_start += length;
    return length == 0 && tasks_is_interrupted() ? LINUX_INTERRUPTED : (int64_t) length;
}

// ---- Settings ----

#define GET_SETTINGS 0x5401
#define SET_SETTINGS 0x5402 // and the two after it, which also wait or forget keys
#define GET_GROUP 0x540F
#define SET_GROUP 0x5410
#define GET_SIZE 0x5413
#define GET_WAITING 0x541B

int64_t linux_terminal_settings(uint64_t command, uint64_t address) {
    struct LinuxTerminal* terminal = &get_input()->terminal;
    const struct Console* console = console_current();
    uint32_t number = 0;

    switch (command) {
        case GET_SETTINGS:
            if (!user_memory_check(address, sizeof(*terminal), true)) {
                return LINUX_BAD_ADDRESS;
            }
            memcpy((void*) address, terminal, sizeof(*terminal));
            return 0;
        case SET_SETTINGS:
        case SET_SETTINGS + 1:
        case SET_SETTINGS + 2:
            if (!user_memory_check(address, sizeof(*terminal), false)) {
                return LINUX_BAD_ADDRESS;
            }
            memcpy(terminal, (const void*) address, sizeof(*terminal));
            tasks_current()->wants_all_keys = !(terminal->local_flags & LOCAL_LINES);
            return 0;
        case GET_SIZE: {
            uint16_t size[4] = { console->rows, console->columns, 0, 0 };

            if (!user_memory_check(address, sizeof(size), true)) {
                return LINUX_BAD_ADDRESS;
            }
            memcpy((void*) address, size, sizeof(size));
            return 0;
        }
        case GET_WAITING:
            number = get_input()->typed_end - get_input()->typed_start;
            // fall through
        case GET_GROUP:
            number = command == GET_GROUP ? (uint32_t) tasks_foreground()->group : number;
            if (!user_memory_check(address, sizeof(number), true)) {
                return LINUX_BAD_ADDRESS;
            }
            memcpy((void*) address, &number, sizeof(number));
            return 0;
        case SET_GROUP:
            if (!user_memory_check(address, sizeof(number), false)) {
                return LINUX_BAD_ADDRESS;
            }
            memcpy(&number, (const void*) address, sizeof(number));
            return linux_set_foreground(number);
        default:
            return LINUX_BAD_VALUE;
    }
}
