#include "terminals.h"
#include "console.h"
#include "linux_calls.h"
#include "memory.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"

#define MOST_TERMINALS 64
#define FIRST_NUMBER (MAX_CONSOLES + 1) // the windows have those before it
#define TYPED_SIZE 4096
#define PRINTED_SIZE 16384
#define ECHO_ROOM 256 // kept free in there, to show what is typed

// Settings, as Linux programs know them
#define INPUT_TO_RETURN 0100
#define INPUT_NO_RETURN 0200
#define INPUT_TO_LINE 0400
#define INPUT_CAN_HOLD 02000 // Ctrl+S and Ctrl+Q
#define INPUT_UTF8 040000
#define OUTPUT_CHANGES 01
#define OUTPUT_RETURNS 04 // a new line also goes to its start
#define OUTPUT_TO_LINE 010
#define LOCAL_SIGNALS 01
#define LOCAL_LINES 02
#define LOCAL_ECHO 010
#define LOCAL_ERASE 020
#define LOCAL_KILL 040
#define LOCAL_ECHO_LINES 0100 // show new lines even if nothing else
#define LOCAL_KEEP 0200 // signals don't forget what was typed
#define LOCAL_ECHO_CONTROL 01000 // as ^C
#define LOCAL_ERASE_LINE 04000
#define LOCAL_MORE 0100000

enum Character {
    CHARACTER_INTERRUPT = 0,
    CHARACTER_QUIT = 1,
    CHARACTER_ERASE = 2,
    CHARACTER_KILL = 3,
    CHARACTER_END = 4,
    CHARACTER_TIME = 5,
    CHARACTER_MINIMUM = 6,
    CHARACTER_START = 8,
    CHARACTER_STOP = 9,
    CHARACTER_PAUSE = 10,
    CHARACTER_LINE = 11,
    CHARACTER_WORD = 14,
    CHARACTER_NEXT = 15,
};

#define SIGNAL_QUIT 3
#define SIGNAL_READ 21 // for a program in the background that wants to read

// What is typed is kept with these
#define ENDS_LINE 0x100
#define ENDS_FILE 0x200 // Ctrl+D, which isn't a character itself

struct Terminal {
    struct Terminal* next;
    int number;
    int keepers;
    int normals;
    int members; // programs that belong to it
    bool was_opened;
    bool is_locked;
    bool is_held; // by Ctrl+S
    bool is_next_plain; // the next character means nothing special
    int session;
    int group;
    uint64_t news;
    uint16_t size[4];
    struct LinuxTerminal settings;

    uint16_t typed[TYPED_SIZE];
    uint32_t typed_start;
    uint32_t typed_length;
    uint32_t line_length; // at the end of it, that can still be corrected
    uint64_t typed_time;
    uint32_t column; // where printing is, to take back a tab
    uint32_t line_column; // and where the line that is being typed starts
    uint8_t printed[PRINTED_SIZE];
    uint32_t printed_start;
    uint32_t printed_length;
};

static struct Terminal* terminals = NULL;

struct Terminal* terminal_find(int number) {
    struct Terminal* terminal = terminals;

    while (terminal != NULL && terminal->number != number) {
        terminal = terminal->next;
    }
    return terminal;
}

struct Terminal* terminal_make() {
    int number = FIRST_NUMBER;

    while (terminal_find(number) != NULL) {
        number++;
    }
    struct Terminal* terminal = number < FIRST_NUMBER + MOST_TERMINALS ? memory_alloc(sizeof(*terminal)) : NULL;
    if (terminal != NULL) {
        terminal->number = number;
        terminal->keepers = 1;
        terminal->is_locked = true;
        linux_terminal_init(&terminal->settings);
        terminal->settings.local_flags |= LOCAL_ERASE | LOCAL_KILL | LOCAL_ECHO_CONTROL | LOCAL_ERASE_LINE;
        terminal->next = terminals;
        terminals = terminal;
    }
    return terminal;
}

static void free_if_unused(struct Terminal* terminal) {
    struct Terminal** place = &terminals;

    if (terminal->keepers > 0 || terminal->normals > 0 || terminal->members > 0) {
        return;
    }
    while (*place != terminal) {
        place = &(*place)->next;
    }
    *place = terminal->next;
    memory_free(terminal);
}

static void send_signal(const struct Terminal* terminal, int group, int signal) {
    for (int i = 1; i < MAX_TASKS && group != 0; i++) {
        struct Task* task = tasks_get(i);

        // groups of other windows can have the same number
        if (task->state != TASK_FREE && task->state != TASK_ENDED && task->program == NULL && task->group == group
            && task->linux_program != NULL && task->linux_program->terminal == terminal) {
            tasks_interrupt(task, signal);
        }
    }
}

static void hang_up(struct Terminal* terminal) {
    struct Task* first = terminal->session != 0 ? tasks_get(terminal->session) : NULL;

    if (first != NULL && first->state != TASK_FREE && first->state != TASK_ENDED && first->group != terminal->group) {
        tasks_interrupt(first, SIGNAL_HANG_UP);
        tasks_interrupt(first, SIGNAL_CONTINUE);
    }
    send_signal(terminal, terminal->group, SIGNAL_HANG_UP);
    send_signal(terminal, terminal->group, SIGNAL_CONTINUE);
}

bool terminal_open(struct Terminal* terminal, enum TerminalEnd end) {
    if (end == TERMINAL_NORMAL && (terminal->is_locked || terminal->keepers == 0)) {
        return false;
    }
    *(end == TERMINAL_KEEPER ? &terminal->keepers : &terminal->normals) += 1;
    terminal->was_opened |= end == TERMINAL_NORMAL;
    return true;
}

void terminal_close(struct Terminal* terminal, enum TerminalEnd end) {
    terminal->news++;
    if (end == TERMINAL_KEEPER) {
        if (--terminal->keepers == 0) {
            hang_up(terminal);
        }
    } else {
        terminal->normals--;
    }
    free_if_unused(terminal);
}

void terminal_join(struct Terminal* terminal) {
    if (terminal != NULL) {
        terminal->members++;
    }
}

void terminal_leave(struct Terminal* terminal) {
    if (terminal != NULL) {
        terminal->members--;
        free_if_unused(terminal);
    }
}

void terminal_end_session(struct Terminal* terminal) {
    send_signal(terminal, terminal->group, SIGNAL_HANG_UP);
    send_signal(terminal, terminal->group, SIGNAL_CONTINUE);
    terminal->session = 0;
    terminal->group = 0;
}

int terminal_number(const struct Terminal* terminal) {
    return terminal->number;
}

int terminal_session(const struct Terminal* terminal) {
    return terminal->session;
}

int terminal_group(const struct Terminal* terminal) {
    return terminal->group;
}

void terminal_set_session(struct Terminal* terminal, int session, int group) {
    terminal->session = session;
    terminal->group = group;
}

void terminal_set_group(struct Terminal* terminal, int group) {
    terminal->group = group;
}

void terminal_set_locked(struct Terminal* terminal, bool is_locked) {
    terminal->is_locked = is_locked;
}

struct LinuxTerminal* terminal_settings(struct Terminal* terminal) {
    return &terminal->settings;
}

static bool has_setting(const struct Terminal* terminal, uint32_t setting) {
    return terminal->settings.local_flags & setting;
}

void terminal_settings_changed(struct Terminal* terminal) {
    if (!has_setting(terminal, LOCAL_LINES)) {
        terminal->line_length = 0; // everything can be read now
    }
    if (!(terminal->settings.input_flags & INPUT_CAN_HOLD)) {
        terminal->is_held = false;
    }
    terminal->news++;
}

void terminal_forget(struct Terminal* terminal, enum TerminalEnd end, bool typed, bool printed) {
    if (end == TERMINAL_KEEPER) { // for that one it is the other way round
        bool other = typed;

        typed = printed;
        printed = other;
    }
    if (typed) {
        terminal->typed_length = 0;
        terminal->line_length = 0;
    }
    if (printed) {
        terminal->printed_length = 0;
    }
    terminal->news++;
}

const uint16_t* terminal_size(const struct Terminal* terminal) {
    return terminal->size;
}

void terminal_set_size(struct Terminal* terminal, const uint16_t size[4]) {
    if (memcmp(terminal->size, size, sizeof(terminal->size)) != 0) {
        memcpy(terminal->size, size, sizeof(terminal->size));
        send_signal(terminal, terminal->group, SIGNAL_WINDOW);
    }
}

// ---- Printing ----

static bool is_control(uint8_t byte) {
    return byte < ' ' || byte == 127;
}

static bool is_start_of_letter(const struct Terminal* terminal, uint8_t byte) {
    return !(terminal->settings.input_flags & INPUT_UTF8) || (byte & 0xC0) != 0x80;
}

static void move_column(struct Terminal* terminal, uint8_t byte) {
    if (byte == '\r') {
        terminal->column = 0;
        terminal->line_column = 0;
    } else if (byte == '\n') {
        terminal->line_column = terminal->column;
    } else if (byte == '\t') {
        terminal->column = terminal->column / 8 * 8 + 8;
    } else if (byte == '\b') {
        terminal->column -= terminal->column > 0;
    } else if (!is_control(byte) && is_start_of_letter(terminal, byte)) {
        terminal->column++;
    }
}

// There must be room for two.
static void print(struct Terminal* terminal, uint8_t byte) {
    uint32_t flags = terminal->settings.output_flags;

    if ((flags & OUTPUT_CHANGES) && !(byte == '\r' && (flags & OUTPUT_TO_LINE))) {
        move_column(terminal, (flags & OUTPUT_RETURNS) && byte == '\n' ? '\r' : byte);
    }

    if ((flags & OUTPUT_CHANGES) && byte == '\n' && (flags & OUTPUT_RETURNS)) {
        terminal->printed[(terminal->printed_start + terminal->printed_length++) % PRINTED_SIZE] = '\r';
    } else if ((flags & OUTPUT_CHANGES) && byte == '\r' && (flags & OUTPUT_TO_LINE)) {
        byte = '\n';
    }
    terminal->printed[(terminal->printed_start + terminal->printed_length++) % PRINTED_SIZE] = byte;
}

static void show_text(struct Terminal* terminal, const char* text) {
    while (*text != '\0' && terminal->printed_length + 2 <= PRINTED_SIZE) {
        print(terminal, *text++);
    }
}

static void show(struct Terminal* terminal, uint8_t byte) {
    char text[3] = { '^', byte ^ 64, '\0' };

    if (!has_setting(terminal, LOCAL_ECHO)) {
        return;
    }
    if (!is_control(byte) || byte == '\t' || !has_setting(terminal, LOCAL_ECHO_CONTROL)) {
        text[0] = byte;
        text[1] = '\0';
    } else if (!(terminal->settings.output_flags & OUTPUT_CHANGES)) {
        terminal->column += 2; // print() doesn't count then, but Linux does
    }
    show_text(terminal, text);
}

// ---- Typing ----

static uint16_t* typed_at(struct Terminal* terminal, uint32_t index) {
    return &terminal->typed[(terminal->typed_start + index) % TYPED_SIZE];
}

static void add(struct Terminal* terminal, uint16_t character) {
    if (terminal->line_length == 0 && has_setting(terminal, LOCAL_ECHO) && !(character & ENDS_FILE) && character != ('\n' | ENDS_LINE)) {
        terminal->line_column = terminal->column;
    }
    *typed_at(terminal, terminal->typed_length++) = character;
    terminal->typed_time = timer_ms();
    terminal->line_length = character & (ENDS_LINE | ENDS_FILE) || !has_setting(terminal, LOCAL_LINES) ? 0 : terminal->line_length + 1;
}

// How far a tab that was just taken back had moved.
static uint32_t tab_width(struct Terminal* terminal) {
    uint32_t column = 0;

    for (uint32_t i = 1; i <= terminal->line_length; i++) {
        uint8_t byte = *typed_at(terminal, terminal->typed_length - i);

        if (byte == '\t') {
            return 8 - column % 8;
        }
        column += is_control(byte) ? (has_setting(terminal, LOCAL_ECHO_CONTROL) ? 2 : 0) : is_start_of_letter(terminal, byte);
    }
    return 8 - (terminal->line_column + column) % 8;
}

// Take back the last letter of the line.
static void erase(struct Terminal* terminal) {
    bool has_control = has_setting(terminal, LOCAL_ECHO_CONTROL);
    uint8_t byte;

    do {
        byte = *typed_at(terminal, --terminal->typed_length);
        terminal->line_length--;
    } while (!is_start_of_letter(terminal, byte) && terminal->line_length > 0);
    if (!has_setting(terminal, LOCAL_ECHO)) {
        return;
    }
    if (byte == '\t') {
        for (uint32_t width = tab_width(terminal); width > 0; width--) {
            show_text(terminal, "\b");
            if (!(terminal->settings.output_flags & OUTPUT_CHANGES)) {
                terminal->column -= terminal->column > 0;
            }
        }
        return;
    }
    if (is_control(byte) && has_control) {
        show_text(terminal, "\b \b");
    }
    if (!is_control(byte) || has_control) {
        show_text(terminal, "\b \b");
    }
}

static void erase_line(struct Terminal* terminal) {
    if (terminal->line_length == 0) {
        return;
    }
    if (!has_setting(terminal, LOCAL_ECHO) || !has_setting(terminal, LOCAL_KILL) || !has_setting(terminal, LOCAL_ERASE) || !has_setting(terminal, LOCAL_ERASE_LINE)) {
        terminal->typed_length -= terminal->line_length;
        terminal->line_length = 0;
        if (has_setting(terminal, LOCAL_ECHO)) {
            show(terminal, terminal->settings.characters[CHARACTER_KILL]);
            show_text(terminal, has_setting(terminal, LOCAL_KILL) ? "\n" : "");
        }
        return;
    }
    while (terminal->line_length > 0) {
        erase(terminal);
    }
}

static uint8_t last_typed(struct Terminal* terminal) {
    return *typed_at(terminal, terminal->typed_length - 1);
}

static bool is_word(uint8_t byte) {
    return byte >= 128 || byte == '_' || (byte >= '0' && byte <= '9') || ((byte | 32) >= 'a' && (byte | 32) <= 'z');
}

static int find_signal(const struct Terminal* terminal, uint8_t byte) {
    const uint8_t* characters = terminal->settings.characters;

    return byte == 0 || !has_setting(terminal, LOCAL_SIGNALS) ? 0 : byte == characters[CHARACTER_INTERRUPT] ? SIGNAL_INTERRUPT
        : byte == characters[CHARACTER_QUIT] ? SIGNAL_QUIT : byte == characters[CHARACTER_PAUSE] ? SIGNAL_PAUSE_KEY : 0;
}

// Returns whether this was all, because it only corrects the line.
static bool correct_line(struct Terminal* terminal, uint8_t byte) {
    const uint8_t* characters = terminal->settings.characters;
    bool has_more = has_setting(terminal, LOCAL_MORE);

    if (byte == characters[CHARACTER_ERASE]) {
        if (terminal->line_length > 0 && has_setting(terminal, LOCAL_ECHO) && !has_setting(terminal, LOCAL_ERASE)) {
            show(terminal, byte);
            terminal->settings.local_flags &= ~LOCAL_ECHO; // it was shown already
            erase(terminal);
            terminal->settings.local_flags |= LOCAL_ECHO;
        } else if (terminal->line_length > 0) {
            erase(terminal);
        }
    } else if (byte == characters[CHARACTER_KILL]) {
        erase_line(terminal);
    } else if (has_more && byte == characters[CHARACTER_WORD]) {
        while (terminal->line_length > 0 && !is_word(last_typed(terminal))) {
            erase(terminal);
        }
        while (terminal->line_length > 0 && is_word(last_typed(terminal))) {
            erase(terminal);
        }
    } else if (has_more && byte == characters[CHARACTER_NEXT]) {
        terminal->is_next_plain = true;
        if (has_setting(terminal, LOCAL_ECHO) && has_setting(terminal, LOCAL_ECHO_CONTROL)) {
            show_text(terminal, "^\b");
        }
    } else {
        return false;
    }
    return true;
}

static void type(struct Terminal* terminal, uint8_t byte) {
    const uint8_t* characters = terminal->settings.characters;
    uint32_t flags = terminal->settings.input_flags;
    bool is_line = has_setting(terminal, LOCAL_LINES);

    if (terminal->is_next_plain) {
        terminal->is_next_plain = false;
        if (terminal->typed_length < TYPED_SIZE - 1) {
            add(terminal, byte);
            show(terminal, byte);
        }
        return;
    }
    if ((byte == '\r' && (flags & INPUT_NO_RETURN))) {
        return;
    }
    bool is_enter = byte == '\r' && (flags & INPUT_TO_LINE);
    byte = is_enter ? '\n' : byte == '\n' && (flags & INPUT_TO_RETURN) ? '\r' : byte;

    if (byte != 0 && (flags & INPUT_CAN_HOLD) && (byte == characters[CHARACTER_STOP] || byte == characters[CHARACTER_START])) {
        terminal->is_held = byte == characters[CHARACTER_STOP];
        return;
    }
    int signal = find_signal(terminal, byte);
    if (signal != 0) {
        terminal->is_held = false;
        if (!has_setting(terminal, LOCAL_KEEP)) {
            terminal->typed_length = 0;
            terminal->line_length = 0;
        }
        show(terminal, byte);
        send_signal(terminal, terminal->group, signal);
        return;
    }

    if (is_line && byte != 0) {
        if (correct_line(terminal, byte)) {
            return;
        }
        if (byte == characters[CHARACTER_END]) {
            add(terminal, ENDS_FILE);
            return;
        }
        if (byte == '\n' || byte == characters[CHARACTER_LINE]) {
            if (byte != '\n') {
                show(terminal, byte);
            } else if (has_setting(terminal, LOCAL_ECHO) || has_setting(terminal, LOCAL_ECHO_LINES)) {
                show_text(terminal, "\n");
            }
            add(terminal, byte | ENDS_LINE);
            return;
        }
    }
    if (is_line && terminal->typed_length >= TYPED_SIZE - 1) {
        return; // there must be room to end the line
    }
    add(terminal, byte);
    if (is_enter && has_setting(terminal, LOCAL_ECHO)) {
        show_text(terminal, "\n"); // not as ^J, unlike others
    } else {
        show(terminal, byte);
    }
}

static bool has_room_for_typing(const struct Terminal* terminal) {
    // a line that is too long loses its end, but still can be ended
    bool is_only_line = has_setting(terminal, LOCAL_LINES) && terminal->line_length == terminal->typed_length;

    return terminal->typed_length < TYPED_SIZE - (is_only_line ? 0 : 1);
}

// ---- Reading and writing ----

static uint32_t count_readable(const struct Terminal* terminal) {
    return terminal->typed_length - terminal->line_length;
}

static uint32_t read_printed(struct Terminal* terminal, uint8_t* data, uint64_t size) {
    uint32_t length = size < terminal->printed_length ? size : terminal->printed_length;

    for (uint32_t i = 0; i < length; i++) {
        data[i] = terminal->printed[(terminal->printed_start + i) % PRINTED_SIZE];
    }
    terminal->printed_start = (terminal->printed_start + length) % PRINTED_SIZE;
    terminal->printed_length -= length;
    terminal->news++;
    return length;
}

static uint32_t read_typed(struct Terminal* terminal, uint8_t* data, uint64_t size) {
    bool is_line = has_setting(terminal, LOCAL_LINES);
    uint32_t done = 0;

    while (done < size && count_readable(terminal) > 0) {
        uint16_t character = *typed_at(terminal, 0);

        terminal->typed_start = (terminal->typed_start + 1) % TYPED_SIZE;
        terminal->typed_length--;
        if (!(character & ENDS_FILE)) {
            data[done++] = character;
        }
        if (is_line && (character & (ENDS_LINE | ENDS_FILE))) {
            break;
        }
    }
    // Ctrl+D after some text only ends that
    if (is_line && done == size && count_readable(terminal) > 0 && !(data[done - 1] == '\n') && (*typed_at(terminal, 0) & ENDS_FILE)) {
        terminal->typed_start = (terminal->typed_start + 1) % TYPED_SIZE;
        terminal->typed_length--;
    }
    terminal->news++;
    return done;
}

static bool is_in_background(const struct Terminal* terminal) {
    const struct Task* task = tasks_program(tasks_current());

    return task->linux_program != NULL && task->linux_program->terminal == terminal && terminal->group != 0 && task->group != terminal->group;
}

// Can the program have what was typed now? If it reads single characters, it also says how
// many it wants at least, and how long to wait.
static bool is_enough_typed(const struct Terminal* terminal, uint64_t size, uint64_t start) {
    uint32_t count = count_readable(terminal);
    uint64_t minimum = terminal->settings.characters[CHARACTER_MINIMUM];
    uint64_t time = terminal->settings.characters[CHARACTER_TIME] * 100;

    if (has_setting(terminal, LOCAL_LINES)) {
        return count > 0;
    }
    if (minimum == 0) {
        return count > 0 || timer_ms() - start >= time;
    }
    return count >= (minimum < size ? minimum : size) || (count > 0 && time > 0 && timer_ms() - terminal->typed_time >= time);
}

static int64_t read_normal(struct Terminal* terminal, uint8_t* data, uint64_t size, bool can_wait) {
    uint64_t start = timer_ms();

    while (true) {
        if (terminal->keepers == 0) {
            return 0;
        }
        if (is_in_background(terminal)) {
            struct Task* task = tasks_program(tasks_current());

            if ((task->signals_ignored | tasks_current()->signals_blocked) & SIGNAL_BIT(SIGNAL_READ)) {
                return TERMINAL_NOT_YOURS;
            }
            send_signal(terminal, task->group, SIGNAL_READ);
        } else if (is_enough_typed(terminal, size, start)) {
            return read_typed(terminal, data, size);
        } else if (!can_wait) {
            return STREAM_MUST_WAIT;
        }
        if (tasks_is_interrupted()) {
            return STREAM_INTERRUPTED;
        }
        timer_rest();
    }
}

static int64_t read_keeper(struct Terminal* terminal, uint8_t* data, uint64_t size, bool can_wait) {
    while (terminal->printed_length == 0) {
        if (terminal_is_cut(terminal, TERMINAL_KEEPER)) {
            return TERMINAL_NOT_YOURS;
        }
        if (!can_wait) {
            return STREAM_MUST_WAIT;
        }
        if (tasks_is_interrupted()) {
            return STREAM_INTERRUPTED;
        }
        timer_rest();
    }
    return read_printed(terminal, data, size);
}

int64_t terminal_read(struct Terminal* terminal, enum TerminalEnd end, uint8_t* data, uint64_t size, bool can_wait) {
    return end == TERMINAL_KEEPER ? read_keeper(terminal, data, size, can_wait) : read_normal(terminal, data, size, can_wait);
}

int64_t terminal_write(struct Terminal* terminal, enum TerminalEnd end, const uint8_t* data, uint64_t size, bool can_wait) {
    uint64_t done = 0;

    while (done < size) {
        if (end == TERMINAL_NORMAL && terminal->keepers == 0) {
            return done > 0 ? (int64_t) done : TERMINAL_NOT_YOURS;
        }
        if (end == TERMINAL_KEEPER ? has_room_for_typing(terminal) : terminal_can_write(terminal, end)) {
            if (end == TERMINAL_KEEPER) {
                type(terminal, data[done++]);
            } else {
                print(terminal, data[done++]);
            }
            terminal->news++;
            continue;
        }
        if (!can_wait || tasks_is_interrupted()) {
            return done > 0 ? (int64_t) done : can_wait ? STREAM_INTERRUPTED : STREAM_MUST_WAIT;
        }
        timer_rest();
    }

    return done;
}

bool terminal_can_write(const struct Terminal* terminal, enum TerminalEnd end) {
    if (end == TERMINAL_KEEPER) {
        return has_room_for_typing(terminal);
    }
    return terminal->keepers == 0 || (!terminal->is_held && terminal->printed_length + ECHO_ROOM <= PRINTED_SIZE);
}

bool terminal_is_cut(const struct Terminal* terminal, enum TerminalEnd end) {
    return end == TERMINAL_KEEPER ? terminal->was_opened && terminal->normals == 0 : terminal->keepers == 0;
}

uint32_t terminal_waiting(const struct Terminal* terminal, enum TerminalEnd end) {
    return end == TERMINAL_KEEPER ? terminal->printed_length : count_readable(terminal);
}

bool terminal_can_read(const struct Terminal* terminal, enum TerminalEnd end) {
    return terminal_waiting(terminal, end) > 0 || terminal_is_cut(terminal, end);
}

uint64_t terminal_news(const struct Terminal* terminal) {
    return terminal->news;
}
