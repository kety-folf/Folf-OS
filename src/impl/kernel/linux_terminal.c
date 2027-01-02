#include "linux_calls.h"
#include "console.h"
#include "input.h"
#include "keyboard.h"
#include "program.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

#define LETTERS_PER_TURN 1024

// Settings
#define INPUT_NEW_LINES 0400 // Enter gives the character for a new line
#define LOCAL_SIGNALS 01 // Ctrl+C stops the program
#define LOCAL_LINES 02 // give whole lines, which can be corrected first
#define LOCAL_ECHO 010
#define CHARACTER_TIME 5 // in the list of characters: how long to wait for keys
#define CHARACTER_MINIMUM 6 // and for how many

#define BACKSPACE "\x7F" // what Linux programs expect

static struct LinuxInput* get_input() {
    return tasks_current()->linux_program->input;
}

void linux_terminal_init(struct LinuxTerminal* terminal) {
    static const uint8_t characters[19] = { 3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22 };

    terminal->input_flags = 02400; // Enter is a new line, and Ctrl+S waits
    terminal->output_flags = 05;
    terminal->control_flags = 0277;
    terminal->local_flags = LOCAL_SIGNALS | LOCAL_LINES | LOCAL_ECHO | 0100020; // and two that don't matter here
    memcpy(terminal->characters, characters, sizeof(characters));
}

// ---- Writing ----

int64_t linux_terminal_write(const uint8_t* data, uint64_t size) {
    for (uint64_t i = 0; i < size && !tasks_current()->is_stop_wanted; i++) {
        if (i % LETTERS_PER_TURN == LETTERS_PER_TURN - 1) {
            tasks_yield();
        }
        if (i % LETTERS_PER_TURN == 0 && !tasks_is_foreground()) {
            input_make_room();
        }
        linux_screen_write(get_input(), data[i]);
    }

    linux_screen_use_color(&get_input()->screen);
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
    bool has_other_arrows = get_input()->screen.has_other_arrows;

    switch (key) {
        case KEY_UP: add(has_other_arrows ? "\x1BOA" : "\x1B[A"); break;
        case KEY_DOWN: add(has_other_arrows ? "\x1BOB" : "\x1B[B"); break;
        case KEY_RIGHT: add(has_other_arrows ? "\x1BOC" : "\x1B[C"); break;
        case KEY_LEFT: add(has_other_arrows ? "\x1BOD" : "\x1B[D"); break;
        case KEY_HOME: add("\x1B[1~"); break;
        case KEY_END: add("\x1B[4~"); break;
        case KEY_PAGE_UP: add("\x1B[5~"); break;
        case KEY_PAGE_DOWN: add("\x1B[6~"); break;
        case KEY_DELETE: add("\x1B[3~"); break;
        case KEY_BACK_TAB: add("\x1B[Z"); break;
        case '\b': add(BACKSPACE); break;
        case '\n': add(get_input()->terminal.input_flags & INPUT_NEW_LINES ? "\n" : "\r"); break;
        default:
            if (key < 128) {
                add(text);
            }
    }
}

static void read_keys() {
    struct LinuxTerminal* terminal = &get_input()->terminal;

    if (terminal->characters[CHARACTER_MINIMUM] == 0) {
        uint64_t until = timer_ms() + terminal->characters[CHARACTER_TIME] * 100;

        while (!linux_terminal_has_keys()) {
            if (timer_ms() >= until || tasks_is_interrupted()) {
                return; // the program doesn't want to wait for longer
            }
            timer_rest();
        }
    }

    do {
        uint8_t key = keyboard_read_char();

        if (tasks_is_interrupted()) {
            return;
        }
        add_key(key);
        if ((terminal->local_flags & LOCAL_ECHO) && (key == '\n' || (key >= ' ' && key < 127))) {
            linux_screen_write(get_input(), key);
        }
    } while (keyboard_has_typed() && get_input()->typed_end < LINUX_LINE_SIZE - 8);
}

// Which keys should be given to the program, and not do something else?
static void choose_keys() {
    uint32_t flags = get_input()->terminal.local_flags;

    tasks_program(tasks_current())->wants_all_keys = !(flags & LOCAL_LINES);
    tasks_program(tasks_current())->wants_stop_keys = !(flags & (LOCAL_LINES | LOCAL_SIGNALS));
}

bool linux_terminal_has_keys() {
    choose_keys();
    return get_input()->typed_start != get_input()->typed_end || (program_take_foreground() && keyboard_has_typed());
}

uint64_t linux_terminal_news() {
    return console_current()->typed_end;
}

int64_t linux_terminal_read(uint8_t* data, uint64_t size) {
    struct LinuxInput* input = get_input();

    choose_keys();
    linux_screen_use_color(&input->screen); // for what is shown while typing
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
            if (terminal->local_flags & LOCAL_LINES) {
                get_input()->screen.is_placed = false;
            }
            choose_keys();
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
            number += number == 0 && linux_terminal_has_keys() ? 1 : 0;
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

bool linux_terminal_uses_window(const struct Task* task) {
    const struct LinuxInput* input = task->linux_program->input;

    return input->screen.old_cells != NULL || (input->screen.is_placed && !(input->terminal.local_flags & LOCAL_LINES));
}
