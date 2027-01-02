#include "linux_screen.h"
#include "console.h"
#include "linux_program.h"
#include "memory.h"
#include "print.h"
#include "string.h"
#include "tasks.h"

#include <stddef.h>

#define TAB_SIZE 8
#define MAX_NUMBERS 16
#define MAX_NUMBER 9999

#define ESCAPE 27
#define BELL 7
#define SECOND_SET 14
#define FIRST_SET 15
#define DELETE 127

#define DEFAULT -1
#define NORMAL_TEXT PRINT_COLOR_WHITE
#define NORMAL_BACK PRINT_COLOR_BLACK

// A command like "\x1B[1;5H"
struct Command {
    char name;
    char mark; // such as '?', or 0
    int numbers[MAX_NUMBERS]; // 0 if it isn't there
    int count;
};

// ---- Letters ----

// Letters that the screen has, but with another number
struct Letter {
    uint16_t unicode;
    uint8_t code;
};

// What numbers 128 to 255 are on the screen
static const uint16_t screen_letters[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

// Others that look nearly the same
static const struct Letter similar_letters[] = {
    { 0x2018, '\'' }, { 0x2019, '\'' }, { 0x201C, '"' }, { 0x201D, '"' }, { 0x2010, '-' }, { 0x2011, '-' }, { 0x2013, '-' }, { 0x2014, '-' },
    { 0x2026, '.' }, { 0x2022, 7 }, { 0x25CF, 7 }, { 0x25C6, 4 }, { 0x2192, 26 }, { 0x2190, 27 }, { 0x2191, 24 }, { 0x2193, 25 },
    { 0x2501, 196 }, { 0x2503, 179 }, { 0x256D, 218 }, { 0x256E, 191 }, { 0x256F, 217 }, { 0x2570, 192 },
    { 0x25B2, 30 }, { 0x25BC, 31 }, { 0x25B6, 16 }, { 0x25C0, 17 }, { 0x2713, 251 }, { 0x2714, 251 }, { 0x00D7, 'x' },
};

static uint8_t find_letter(uint32_t unicode) {
    for (int i = 0; i < 128; i++) {
        if (screen_letters[i] == unicode) {
            return 128 + i;
        }
    }
    for (size_t i = 0; i < sizeof(similar_letters) / sizeof(similar_letters[0]); i++) {
        if (similar_letters[i].unicode == unicode) {
            return similar_letters[i].code;
        }
    }
    return '?';
}

// For programs that draw lines with normal letters
static uint8_t get_line(uint8_t letter) {
    static const struct Letter lines[] = {
        { 'j', 217 }, { 'k', 191 }, { 'l', 218 }, { 'm', 192 }, { 'n', 197 }, { 'q', 196 }, { 't', 195 }, { 'u', 180 }, { 'v', 193 },
        { 'w', 194 }, { 'x', 179 }, { 'a', 177 }, { '`', 4 }, { 'f', 248 }, { 'g', 241 }, { 'h', 176 }, { '~', 250 }, { '0', 219 },
        { ',', 27 }, { '+', 26 }, { '.', 25 }, { '-', 24 }, { 'y', 243 }, { 'z', 242 }, { '{', 227 }, { '}', 156 }, { 'o', 196 }, { 's', 196 },
        { 'p', 196 }, { 'r', 196 },
    };

    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        if (lines[i].unicode == letter) {
            return lines[i].code;
        }
    }
    return letter;
}

// ---- Colors ----

static uint8_t get_color(const struct LinuxCursor* cursor) {
    uint8_t text = cursor->text_color == DEFAULT ? NORMAL_TEXT : cursor->text_color | (cursor->is_bold ? 8 : 0);
    uint8_t back = cursor->back_color == DEFAULT ? NORMAL_BACK : cursor->back_color;

    return cursor->is_reversed ? back | text << 4 : text | back << 4;
}

void linux_screen_use_color(const struct LinuxScreen* screen) {
    tasks_current()->color = get_color(&screen->now);
}

// The same 16 colors, in the order of Linux
static int get_basic(int number) {
    static const uint8_t colors[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

    return colors[number % 8] | (number >= 8 ? 8 : 0);
}

static int find_nearest(const int color[3]) {
    int best = 0;
    int best_distance = INT32_MAX;

    for (int i = 0; i < 16; i++) {
        int distance = 0;

        for (int j = 0; j < 3; j++) { // red, green and blue
            int value = (i >> (2 - j) & 1 ? 0xAA : 0) + (i & 8 ? 0x55 : 0);
            if (i == PRINT_COLOR_BROWN && j == 1) {
                value = 0x55; // or it would be dark yellow
            }
            distance += (color[j] - value) * (color[j] - value);
        }
        if (distance < best_distance) {
            best = i;
            best_distance = distance;
        }
    }
    return best;
}

// One of 256 colors
static int get_from_many(int number) {
    if (number < 16) {
        return get_basic(number);
    }

    int color[3];
    for (int i = 0; i < 3; i++) {
        static const int parts[3] = { 36, 6, 1 };
        int step = (number - 16) / parts[i] % 6;
        color[i] = number >= 232 ? 8 + (number - 232) * 10 : step == 0 ? 0 : 55 + 40 * step;
    }
    return find_nearest(color);
}

// The color after number 38 or 48. Returns how many numbers it used.
static int read_color(const int* numbers, int count, int* color) {
    if (count >= 2 && numbers[0] == 5) {
        *color = get_from_many(numbers[1] & 0xFF);
        return 2;
    }
    if (count >= 4 && numbers[0] == 2) {
        const int exact[3] = { numbers[1] & 0xFF, numbers[2] & 0xFF, numbers[3] & 0xFF };
        *color = find_nearest(exact);
        return 4;
    }
    return count;
}

static void set_color(struct LinuxCursor* cursor, const int* numbers, int count) {
    for (int i = 0; i < count; i++) {
        int number = numbers[i];

        if (number == 0) {
            cursor->text_color = DEFAULT;
            cursor->back_color = DEFAULT;
            cursor->is_bold = false;
            cursor->is_reversed = false;
        } else if (number == 1) {
            cursor->is_bold = true;
        } else if (number == 21 || number == 22) {
            cursor->is_bold = false;
        } else if (number == 7 || number == 27) {
            cursor->is_reversed = number == 7;
        } else if (number >= 30 && number <= 37) {
            cursor->text_color = get_basic(number - 30);
        } else if (number >= 40 && number <= 47) {
            cursor->back_color = get_basic(number - 40);
        } else if (number >= 90 && number <= 97) {
            cursor->text_color = get_basic(number - 90 + 8);
        } else if (number >= 100 && number <= 107) {
            cursor->back_color = get_basic(number - 100 + 8);
        } else if (number == 39) {
            cursor->text_color = DEFAULT;
        } else if (number == 49) {
            cursor->back_color = DEFAULT;
        } else if (number == 38 || number == 48) {
            i += read_color(numbers + i + 1, count - i - 1, number == 38 ? &cursor->text_color : &cursor->back_color);
        }
    }
}

// ---- Cells ----

static int limit(int value, int lowest, int highest) {
    return value < lowest ? lowest : value > highest ? highest : value;
}

static uint16_t* get_cell(const struct Console* console, int column, int row) {
    return &console->cells[column + row * console->stride];
}

static void clear(const struct LinuxScreen* screen, int column, int row, int count) {
    uint16_t empty = ' ' | get_color(&screen->now) << 8;
    uint16_t* cell = get_cell(console_current(), column, row);

    for (int i = 0; i < count; i++) {
        cell[i] = empty;
    }
}

static void clear_rows(const struct LinuxScreen* screen, int first, int end) {
    for (int row = first; row < end; row++) {
        clear(screen, 0, row, console_current()->stride); // also what is too wide to be visible
    }
}

// Move the rows from top to bottom up, or down if count is below 0. Empty ones come in.
static void move_rows(const struct LinuxScreen* screen, int top, int bottom, int count) {
    const struct Console* console = console_current();
    int rows = bottom - top + 1;

    count = limit(count, -rows, rows);
    int kept = rows - (count < 0 ? -count : count);
    memmove(get_cell(console, 0, count < 0 ? top - count : top), get_cell(console, 0, count < 0 ? top : top + count),
        kept * console->stride * sizeof(uint16_t));
    if (count > 0) {
        clear_rows(screen, bottom + 1 - count, bottom + 1);
    } else {
        clear_rows(screen, top, top - count);
    }
}

// Move the rest of the row to the right, or to the left if count is below 0.
static void move_letters(const struct LinuxScreen* screen, int count) {
    const struct Console* console = console_current();
    int room = console->columns - console->column;
    int distance = limit(count < 0 ? -count : count, 0, room);
    uint16_t* start = get_cell(console, console->column, console->row);

    if (count > 0) {
        memmove(start + distance, start, (room - distance) * sizeof(uint16_t));
        clear(screen, console->column, console->row, distance);
    } else {
        memmove(start, start + distance, (room - distance) * sizeof(uint16_t));
        clear(screen, console->columns - distance, console->row, distance);
    }
}

// ---- Moving the cursor ----

static void move_to(struct LinuxScreen* screen, int column, int row) {
    const struct Console* console = console_current();

    screen->is_at_end = false;
    print_move_cursor(limit(column, 0, console->columns - 1), limit(row, 0, console->rows - 1));
}

static void forget_region(struct LinuxScreen* screen) {
    screen->top = 0;
    screen->bottom = console_current()->rows - 1;
    screen->known_rows = console_current()->rows;
}

static void go_down(struct LinuxScreen* screen) {
    const struct Console* console = console_current();

    if (console->row == screen->bottom) {
        move_rows(screen, screen->top, screen->bottom, 1);
    } else {
        move_to(screen, console->column, console->row + 1);
    }
    screen->is_at_end = false;
}

static void go_up(struct LinuxScreen* screen) {
    const struct Console* console = console_current();

    if (console->row == screen->top) {
        move_rows(screen, screen->top, screen->bottom, -1);
    } else {
        move_to(screen, console->column, console->row - 1);
    }
    screen->is_at_end = false;
}

static void save_cursor(const struct LinuxScreen* screen, struct LinuxCursor* saved) {
    *saved = screen->now;
    saved->column = console_current()->column;
    saved->row = console_current()->row;
}

static void restore_cursor(struct LinuxScreen* screen, const struct LinuxCursor* saved) {
    screen->now = *saved;
    move_to(screen, saved->column, saved->row);
}

static void write_letter(struct LinuxScreen* screen, uint8_t letter) {
    const struct Console* console = console_current();

    if (screen->is_at_end && console->column == console->columns - 1 && !screen->is_cut) {
        go_down(screen);
        move_to(screen, 0, console->row);
    }
    if (screen->is_inserting) {
        move_letters(screen, 1);
    }
    *get_cell(console, console->column, console->row) = letter | get_color(&screen->now) << 8;

    // Only the next letter goes to the next row. Programs count on this, or they
    // couldn't use the last cell of the screen.
    if (console->column < console->columns - 1) {
        move_to(screen, console->column + 1, console->row);
    } else {
        screen->is_at_end = true;
    }
}

// ---- The second screen ----

static void use_second(struct LinuxScreen* screen) {
    const struct Console* console = console_current();
    size_t size = console->rows * console->stride * sizeof(uint16_t);

    if (screen->old_cells != NULL) {
        return;
    }
    screen->old_cells = memory_alloc(size);
    if (screen->old_cells != NULL) { // otherwise it stays on the first one
        memcpy(screen->old_cells, console->cells, size);
        screen->old_rows = console->rows;
        save_cursor(screen, &screen->old_cursor);
        clear_rows(screen, 0, console->rows);
    }
}

static void use_first(struct LinuxScreen* screen) {
    const struct Console* console = console_current();

    if (screen->old_cells == NULL) {
        return;
    }

    // If there are fewer rows now, keep those around the cursor.
    int lost = limit(screen->old_cursor.row - console->rows + 1, 0, screen->old_rows);
    int rows = limit(screen->old_rows - lost, 0, console->rows);
    memcpy(console->cells, screen->old_cells + lost * console->stride, rows * console->stride * sizeof(uint16_t));
    screen->old_cursor.row -= lost;
    restore_cursor(screen, &screen->old_cursor);
    clear_rows(screen, rows, console->rows);
    memory_free(screen->old_cells);
    screen->old_cells = NULL;
}

void linux_screen_init(struct LinuxScreen* screen) {
    memset(screen, 0, sizeof(*screen));
    screen->now.text_color = DEFAULT;
    screen->now.back_color = DEFAULT;
    screen->saved = screen->now;
}

void linux_screen_end(struct LinuxScreen* screen) {
    set_color(&screen->now, (const int[1]) { 0 }, 1);
    use_first(screen);
}

// ---- Commands ----

static void answer(struct LinuxInput* input, const char* text) {
    while (*text != '\0' && input->typed_end < LINUX_LINE_SIZE) {
        input->typed[input->typed_end++] = *text++;
    }
}

static char* add_number(char* text, int number) {
    if (number >= 10) {
        text = add_number(text, number / 10);
    }
    *text++ = '0' + number % 10;
    return text;
}

static void answer_question(struct LinuxInput* input, int number) {
    char text[16] = "\x1B[";

    if (number == 5) {
        answer(input, "\x1B[0n"); // all is well
    } else if (number == 6) {
        char* end = add_number(text + 2, console_current()->row + 1);
        *end++ = ';';
        end = add_number(end, console_current()->column + 1);
        *end++ = 'R';
        *end = '\0';
        answer(input, text);
    }
}

static void erase(struct LinuxScreen* screen, int part) {
    const struct Console* console = console_current();

    if (part == 0) {
        clear(screen, console->column, console->row, console->columns - console->column);
        clear_rows(screen, console->row + 1, console->rows);
    } else if (part == 1) {
        clear_rows(screen, 0, console->row);
        clear(screen, 0, console->row, console->column + 1);
    } else if (part == 2 || part == 3) {
        clear_rows(screen, 0, console->rows);
    }
}

static void erase_in_row(struct LinuxScreen* screen, int part) {
    const struct Console* console = console_current();
    int start = part == 0 ? console->column : 0;
    int end = part == 1 ? console->column + 1 : console->columns;

    if (part <= 2) {
        clear(screen, start, console->row, end - start);
    }
}

static void set_option(struct LinuxScreen* screen, char mark, int number, bool is_on) {
    if (mark == 0) {
        if (number == 4) {
            screen->is_inserting = is_on;
        }
        return;
    }
    if (mark != '?') {
        return;
    }

    switch (number) {
        case 1: screen->has_other_arrows = is_on; break;
        case 7: screen->is_cut = !is_on; break;
        case 25: tasks_program(tasks_current())->hides_cursor = !is_on; break;
        case 47:
        case 1047:
        case 1049: is_on ? use_second(screen) : use_first(screen); break;
        case 1048: is_on ? save_cursor(screen, &screen->saved) : restore_cursor(screen, &screen->saved); break;
    }
}

static void set_region(struct LinuxScreen* screen, int top, int bottom) {
    int rows = console_current()->rows;

    bottom = bottom == 0 || bottom > rows ? rows : bottom;
    if (top < bottom) {
        screen->top = top - 1;
        screen->bottom = bottom - 1;
        move_to(screen, 0, 0);
    }
}

static void run_command(struct LinuxInput* input, const struct Command* command) {
    struct LinuxScreen* screen = &input->screen;
    const struct Console* console = console_current();
    int column = console->column;
    int row = console->row;
    int number = command->numbers[0];
    int count = number > 0 ? number : 1; // for most of them, nothing means once

    if (command->mark != 0 && command->name != 'h' && command->name != 'l') {
        return; // such as questions that only some terminals understand
    }
    // moving up and down stops at the region, if it starts inside
    int highest = row >= screen->top ? screen->top : 0;
    int lowest = row <= screen->bottom ? screen->bottom : console->rows - 1;

    switch (command->name) {
        case 'A': move_to(screen, column, limit(row - count, highest, row)); break;
        case 'B':
        case 'e': move_to(screen, column, limit(row + count, row, lowest)); break;
        case 'C':
        case 'a': move_to(screen, column + count, row); break;
        case 'D': move_to(screen, column - count, row); break;
        case 'E': move_to(screen, 0, limit(row + count, row, lowest)); break;
        case 'F': move_to(screen, 0, limit(row - count, highest, row)); break;
        case 'G':
        case '`': move_to(screen, count - 1, row); break;
        case 'd':
            screen->is_placed = true;
            move_to(screen, column, count - 1);
            break;
        case 'H':
        case 'f':
            screen->is_placed = true;
            move_to(screen, command->numbers[1] - 1, count - 1);
            break;
        case 'J': erase(screen, number); break;
        case 'K': erase_in_row(screen, number); break;
        case 'X': clear(screen, column, row, limit(count, 0, console->columns - column)); break;
        case '@': move_letters(screen, count); break;
        case 'P': move_letters(screen, -count); break;
        case 'L':
        case 'M':
            if (row >= screen->top && row <= screen->bottom) {
                move_rows(screen, row, screen->bottom, command->name == 'L' ? -count : count);
                move_to(screen, 0, row);
            }
            break;
        case 'S': move_rows(screen, screen->top, screen->bottom, count); break;
        case 'T': move_rows(screen, screen->top, screen->bottom, -count); break;
        case 'm': set_color(&screen->now, command->numbers, command->count); break;
        case 'r': set_region(screen, count, command->numbers[1]); break;
        case 's': save_cursor(screen, &screen->saved); break;
        case 'u': restore_cursor(screen, &screen->saved); break;
        case 'n': answer_question(input, number); break;
        case 'c': answer(input, "\x1B[?6c"); break; // what it is
        case 'h':
        case 'l':
            for (int i = 0; i < command->count; i++) {
                set_option(screen, command->mark, command->numbers[i], command->name == 'h');
            }
            break;
    }
}

static void read_command(const char* text, uint32_t length, struct Command* command) {
    *command = (struct Command) { .name = text[length - 1], .count = 1 };

    for (uint32_t i = 1; i < length - 1; i++) {
        int* number = &command->numbers[command->count - 1];

        if (text[i] >= '0' && text[i] <= '9') {
            *number = limit(*number * 10 + text[i] - '0', 0, MAX_NUMBER);
        } else if ((text[i] == ';' || text[i] == ':') && command->count < MAX_NUMBERS) {
            command->count++;
        } else if (text[i] != ';' && text[i] != ':') {
            command->mark = text[i];
        }
    }
}

static void choose_set(struct LinuxScreen* screen, int set) {
    screen->set = set;
    screen->now.has_lines = screen->lines_sets[set];
}

// A command of one letter
static void run_short(struct LinuxScreen* screen, char name) {
    switch (name) {
        case '7': save_cursor(screen, &screen->saved); break;
        case '8': restore_cursor(screen, &screen->saved); break;
        case 'D': go_down(screen); break;
        case 'M': go_up(screen); break;
        case 'E':
            go_down(screen);
            move_to(screen, 0, console_current()->row);
            break;
        case 'c': { // start again
            uint16_t* old_cells = screen->old_cells;
            struct LinuxCursor old_cursor = screen->old_cursor;
            int old_rows = screen->old_rows;

            linux_screen_init(screen);
            screen->old_cells = old_cells;
            screen->old_cursor = old_cursor;
            screen->old_rows = old_rows;
            forget_region(screen);
            tasks_program(tasks_current())->hides_cursor = false;
            clear_rows(screen, 0, console_current()->rows);
            move_to(screen, 0, 0);
            break;
        }
    }
}

// Is this command complete, after adding its last byte? length is without Escape.
static bool is_complete(const char* text, uint32_t length, uint8_t last) {
    switch (text[0]) {
        case '[': return length > 1 && last >= '@' && last <= '~';
        case ']': // texts such as the title of the window, or a color
            return last == BELL || (length == 2 && last == 'R') || (text[1] == 'P' && length == 9);
        case 'P':
        case '_':
        case '^':
        case 'X': return last == BELL;
        case '(':
        case ')':
        case '#':
        case '%':
        case ' ': return length == 2;
        default: return true;
    }
}

static bool is_text_command(char first) {
    return first == ']' || first == 'P' || first == '_' || first == '^' || first == 'X';
}

// True if this byte belongs to a command.
static bool take_command(struct LinuxInput* input, uint8_t byte) {
    struct LinuxScreen* screen = &input->screen;
    struct Command command;

    if (byte == ESCAPE) {
        screen->length = 1;
        return true;
    }
    if (screen->length == 0) {
        return false;
    }
    if (byte == 24 || byte == 26) {
        screen->length = 0; // these stop it
        return true;
    }

    uint32_t length = screen->length;
    bool is_text = length > 1 && is_text_command(screen->command[0]);
    if (byte < ' ' && !is_text) {
        return false; // this one is done first
    }
    if (length <= sizeof(screen->command)) {
        screen->command[length - 1] = byte;
        screen->length++;
    } else if (!is_text) {
        screen->length = 0; // too long
        return true;
    }

    const char* text = screen->command;
    if (length == 1 && is_text_command(byte)) {
        return true; // the text follows, and Escape or a bell ends it
    }
    if (!is_complete(text, length, byte)) {
        return true;
    }
    screen->length = 0;
    if (text[0] == '[') {
        read_command(text, length, &command);
        run_command(input, &command);
    } else if (text[0] == '(' || text[0] == ')') {
        screen->lines_sets[text[0] == ')'] = byte == '0';
        choose_set(screen, screen->set);
    } else if (length == 1) {
        run_short(screen, byte);
    }
    return true;
}

// ---- All bytes ----

// Letters that aren't in the English alphabet are two to four bytes.
static void take_letter(struct LinuxScreen* screen, uint8_t byte) {
    if (byte >= 0xC0) {
        screen->letter_bytes = byte >= 0xF0 ? 3 : byte >= 0xE0 ? 2 : 1;
        screen->letter = byte & (0x3F >> screen->letter_bytes);
        return;
    }
    if (screen->letter_bytes == 0) {
        write_letter(screen, '?'); // the middle of one, without a start
        return;
    }
    screen->letter = screen->letter << 6 | (byte & 0x3F);
    if (--screen->letter_bytes > 0) {
        return;
    }
    // these change the letter before them, or are invisible
    bool is_nothing = (screen->letter >= 0x300 && screen->letter < 0x370) || (screen->letter >= 0x200B && screen->letter <= 0x200F)
        || (screen->letter >= 0xFE00 && screen->letter <= 0xFE0F) || screen->letter == 0xFEFF;
    if (!is_nothing) {
        write_letter(screen, find_letter(screen->letter));
    }
}

static void take_control(struct LinuxInput* input, uint8_t byte) {
    struct LinuxScreen* screen = &input->screen;
    const struct Console* console = console_current();
    bool is_new_line = (input->terminal.output_flags & 5) == 5; // or the column stays the same

    switch (byte) {
        case '\b': move_to(screen, console->column - 1, console->row); break;
        case '\r': move_to(screen, 0, console->row); break;
        case '\t': move_to(screen, (console->column / TAB_SIZE + 1) * TAB_SIZE, console->row); break;
        case '\n':
        case '\v':
        case '\f':
            go_down(screen);
            if (is_new_line) {
                move_to(screen, 0, console->row);
            }
            break;
        case FIRST_SET:
        case SECOND_SET: choose_set(screen, byte == SECOND_SET); break;
    }
}

void linux_screen_write(struct LinuxInput* input, uint8_t byte) {
    struct LinuxScreen* screen = &input->screen;

    if (screen->known_rows != console_current()->rows) {
        forget_region(screen);
    }
    if (take_command(input, byte) || byte == DELETE) {
        return;
    }
    if (byte < ' ') {
        take_control(input, byte);
    } else if (byte >= 128) {
        take_letter(screen, byte);
    } else {
        screen->letter_bytes = 0;
        write_letter(screen, screen->now.has_lines ? get_line(byte) : byte);
    }
}
