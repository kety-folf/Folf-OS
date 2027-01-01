// Tests for the screen of Linux programs. Runs on the build machine: make test
#include "linux_screen.h"
#include "console.h"
#include "linux_program.h"
#include "memory.h"
#include "print.h"
#include "tasks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define NORMAL 0x0F
#define RANDOM_ROUNDS 3000

// ---- The rest of the kernel ----

static struct Console console;
static struct Task task;
static struct LinuxInput input;
static int blocks_used = 0;
static bool is_memory_full = false;

struct Console* console_current() { return &console; }
struct Task* tasks_current() { return &task; }
void* memory_alloc(size_t size) {
    if (is_memory_full) {
        return NULL;
    }
    blocks_used++;
    return malloc(size);
}
void memory_free(void* memory) {
    blocks_used -= memory != NULL;
    free(memory);
}
void print_move_cursor(int column, int row) {
    CHECK(column >= 0 && column < console.columns && row >= 0 && row < console.rows);
    console.column = column;
    console.row = row;
}

// ---- Help ----

static void start(int columns, int rows) {
    linux_screen_end(&input.screen);
    memset(&input, 0, sizeof(input));
    linux_screen_init(&input.screen);
    input.terminal.output_flags = 05;
    task.hides_cursor = false;
    console.cells = console.memory;
    console.stride = CONSOLE_MAX_COLUMNS;
    console.columns = columns;
    console.rows = rows;
    console.column = 0;
    console.row = 0;
    for (int i = 0; i < CONSOLE_MAX_COLUMNS * CONSOLE_MAX_ROWS; i++) {
        console.memory[i] = ' ' | NORMAL << 8;
    }
}

static void type(const char* text) {
    while (*text != '\0') {
        linux_screen_write(&input, *text++);
    }
}

static uint16_t get(int column, int row) {
    return console.cells[column + row * console.stride];
}

// The rows are separated by '|', without the spaces at their ends.
static bool shows(const char* wanted) {
    char text[4096];
    size_t length = 0;

    for (int row = 0; row < console.rows; row++) {
        size_t end = length;
        for (int column = 0; column < console.columns; column++) {
            text[length++] = get(column, row) & 0xFF;
            end = text[length - 1] != ' ' ? length : end;
        }
        length = end;
        text[length++] = '|';
    }
    text[length - 1] = '\0';
    if (strcmp(text, wanted) != 0) {
        printf("wanted: %s\n   got: %s\n", wanted, text);
    }
    return strcmp(text, wanted) == 0;
}

static bool is_at(int column, int row) {
    if (console.column != column || console.row != row) {
        printf("the cursor is at %d, %d\n", console.column, console.row);
    }
    return console.column == column && console.row == row;
}

static bool answers(const char* wanted) {
    bool is_right = input.typed_end == strlen(wanted) && memcmp(input.typed, wanted, input.typed_end) == 0;
    input.typed_end = 0;
    return is_right;
}

// ---- Tests ----

static void test_text() {
    start(5, 3);
    type("ab\ncd");
    CHECK(shows("ab|cd|") && is_at(2, 1));
    type("efg"); // the row is full, but the cursor only moves with the next letter
    CHECK(shows("ab|cdefg|") && is_at(4, 1));
    type("h");
    CHECK(shows("ab|cdefg|h") && is_at(1, 2));
    type("\n");
    CHECK(shows("cdefg|h|") && is_at(0, 2));
    type("12345\nx"); // no empty row in between
    CHECK(shows("h|12345|x"));
    type("\rAB\bC\x07");
    CHECK(shows("h|12345|AC") && is_at(2, 2));

    start(20, 2);
    type("a\tb\tc\td");
    CHECK(shows("a       b       c  d|"));
    input.terminal.output_flags = 0; // the column stays
    type("\x1B[H\x1B[2Jab\ncd");
    CHECK(shows("ab|  cd"));

    // the last cell of the screen can be used without moving everything
    start(3, 2);
    type("abcdef");
    CHECK(shows("abc|def"));
    type("\x1B[?7l\x1B[Hxyzw\x1B[?7h"); // letters after the end
    CHECK(shows("xyw|def"));
}

static void test_moving() {
    start(10, 5);
    type("\x1B[3;4Hx");
    CHECK(is_at(4, 2) && shows("||   x||"));
    type("\x1B[A"); CHECK(is_at(4, 1));
    type("\x1B[2B"); CHECK(is_at(4, 3));
    type("\x1B[3C"); CHECK(is_at(7, 3));
    type("\x1B[0D"); CHECK(is_at(6, 3));
    type("\x1B[99D\x1B[99A"); CHECK(is_at(0, 0));
    type("\x1B[999;999H"); CHECK(is_at(9, 4));
    type("\x1B[99999999999999999999B"); CHECK(is_at(9, 4));
    type("\x1B[3G\x1B[2d"); CHECK(is_at(2, 1));
    type("\x1B[E"); CHECK(is_at(0, 2));
    type("\x1B[4C\x1B[2F"); CHECK(is_at(0, 0));
    type("\x1B[2;3H\x1B""7\x1B[31m\x1B[H\x1B""8"); CHECK(is_at(2, 1));
    type("z"); CHECK(get(2, 1) == ('z' | NORMAL << 8)); // the color too
    type("\x1B[s\x1B[H\x1B[u"); CHECK(is_at(3, 1));
    type("\x1B[;5H"); CHECK(is_at(4, 0));
    type("\x1B[2\n;3Hy"); CHECK(is_at(3, 1)); // other characters inside are done first
    type("\x1B[5\x18q"); CHECK(get(3, 1) == ('q' | NORMAL << 8)); // stopped
}

static void test_erasing() {
    start(5, 3);
    type("abcdefghijklmno\x1B[2;3H");
    type("\x1B[K"); CHECK(shows("abcde|fg|klmno") && is_at(2, 1));
    type("\x1B[1;3H\x1B[1K"); CHECK(shows("   de|fg|klmno"));
    type("\x1B[2K"); CHECK(shows("|fg|klmno"));
    type("\x1B[2;2H\x1B[J"); CHECK(shows("|f|"));
    type("\x1B[Habcdefghijklmno\x1B[2;3H\x1B[1J"); CHECK(shows("|   ij|klmno"));
    type("\x1B[3;2H\x1B[2X"); CHECK(shows("|   ij|k  no"));
    type("\x1B[2J"); CHECK(shows("||") && is_at(1, 2));
    type("\x1B[44m\x1B[H\x1B[K"); CHECK(get(3, 0) == (' ' | 0x1F << 8)); // with the color of the back
    type("\x1B[0m\x1B" "c"); CHECK(get(3, 0) == (' ' | NORMAL << 8) && is_at(0, 0));
}

static void test_inserting() {
    start(6, 5);
    type("abcdef\x1B[1;3H\x1B[2@"); CHECK(shows("ab  cd||||"));
    type("\x1B[3P"); CHECK(shows("abd||||"));
    type("\x1B[99P"); CHECK(shows("ab||||"));
    type("\x1B[4h\x1B[HXY\x1B[4l"); CHECK(shows("XYab||||"));
    type("Z"); CHECK(shows("XYZb||||"));
    type("\x1B[H\x1B[2J1\n2\n3\n4\n5\x1B[2;2H");
    type("\x1B[L"); CHECK(shows("1||2|3|4") && is_at(0, 1));
    type("\x1B[2M"); CHECK(shows("1|3|4||"));
    type("\x1B[99L"); CHECK(shows("1||||"));
}

static void test_region() {
    start(6, 5);
    type("1\n2\n3\n4\n5\x1B[2;4r");
    CHECK(is_at(0, 0));
    type("\x1B[4;1H\n"); CHECK(shows("1|3|4||5") && is_at(0, 3));
    type("\x1B[2;1H\x1BM"); CHECK(shows("1||3|4|5") && is_at(0, 1));
    type("\x1B[S"); CHECK(shows("1|3|4||5"));
    type("\x1B[2T"); CHECK(shows("1|||3|5"));
    type("\x1B[99T"); CHECK(shows("1||||5"));
    type("\x1B[5;1H\n"); CHECK(shows("1||||5") && is_at(0, 4)); // outside, nothing moves
    type("\x1B[L\x1B[M"); CHECK(shows("1||||5"));
    type("\x1B[3;1H\x1B[9A"); CHECK(is_at(0, 1)); // it stops at the region
    type("\x1B[9B"); CHECK(is_at(0, 3));
    type("\x1B[4;2r\x1B[9;99r"); CHECK(input.screen.top == 1 && input.screen.bottom == 3); // wrong ones
    console.rows = 4; // another size: everything moves again
    type("\x1B[4;1H\n"); CHECK(shows("|||"));
    type("\x1B[r"); CHECK(input.screen.top == 0 && input.screen.bottom == 3);
}

static uint8_t color_after(const char* text) {
    type("\x1B[0m\x1B[H");
    type(text);
    type("x");
    return get(0, 0) >> 8;
}

static void test_colors() {
    start(10, 2);
    CHECK(color_after("") == 0x0F);
    CHECK(color_after("\x1B[31m") == 0x04);
    CHECK(color_after("\x1B[1;31m") == 0x0C);
    CHECK(color_after("\x1B[1;31;22m") == 0x04);
    CHECK(color_after("\x1B[34;43m") == 0x61);
    CHECK(color_after("\x1B[7m") == 0xF0);
    CHECK(color_after("\x1B[7m\x1B[7m") == 0xF0); // twice is the same as once
    CHECK(color_after("\x1B[7;27m") == 0x0F);
    CHECK(color_after("\x1B[92m") == 0x0A);
    CHECK(color_after("\x1B[104m") == 0x9F);
    CHECK(color_after("\x1B[31;42m\x1B[m") == 0x0F);
    CHECK(color_after("\x1B[31;42;39;49m") == 0x0F);
    CHECK(color_after("\x1B[38;5;9m") == 0x0C);
    CHECK(color_after("\x1B[38;5;196m") == 0x04 || color_after("\x1B[38;5;196m") == 0x0C);
    CHECK(color_after("\x1B[48;5;17;31m") == 0x14 || color_after("\x1B[48;5;17;31m") == 0x04); // the one after it counts
    CHECK(color_after("\x1B[38;2;255;255;255m") == 0x0F);
    CHECK(color_after("\x1B[38:2:0:0:170m") == 0x01);
    CHECK(color_after("\x1B[38;5m\x1B[38m\x1B[38;2;1m") == 0x0F); // not complete
    task.color = 0;
    linux_screen_use_color(&input.screen);
    CHECK(task.color == 0x0F);
}

static void test_letters() {
    start(20, 2);
    type("\xC3\xA9\xE2\x94\x80\xE2\x94\x82\xE2\x80\x99\xF0\x9F\x98\x80x");
    CHECK((get(0, 0) & 0xFF) == 130 && (get(1, 0) & 0xFF) == 196 && (get(2, 0) & 0xFF) == 179 && (get(3, 0) & 0xFF) == '\'');
    CHECK((get(4, 0) & 0xFF) == '?' && (get(5, 0) & 0xFF) == 'x' && is_at(6, 0));
    type("\re\xCC\x81\xC3z\x80"); // one that changes the letter before it, one that isn't complete, and only the end
    CHECK((get(0, 0) & 0xFF) == 'e' && (get(1, 0) & 0xFF) == 'z' && (get(2, 0) & 0xFF) == '?' && is_at(3, 0));

    type("\r\x1B)0q\x0Eqx\x0Fq");
    CHECK((get(0, 0) & 0xFF) == 'q' && (get(1, 0) & 0xFF) == 196 && (get(2, 0) & 0xFF) == 179 && (get(3, 0) & 0xFF) == 'q');
    type("\r\x1B(0l\x1B(Bl");
    CHECK((get(0, 0) & 0xFF) == 218 && (get(1, 0) & 0xFF) == 'l');
}

static void test_others() {
    start(10, 4);
    type("\x1B[3;4H\x1B[6n"); CHECK(answers("\x1B[3;4R"));
    type("\x1B[5n"); CHECK(answers("\x1B[0n"));
    type("\x1B[c"); CHECK(answers("\x1B[?6c"));
    type("\x1B[>c\x1B[?6n\x1B[>4;2m\x1B[?u"); CHECK(answers("")); // for other terminals
    CHECK(is_at(3, 2));
    type("\x1B[?25l"); CHECK(task.hides_cursor);
    type("\x1B[?25h"); CHECK(!task.hides_cursor);
    type("\x1B[?1h"); CHECK(input.screen.has_other_arrows);
    type("\x1B[?1;2004l"); CHECK(!input.screen.has_other_arrows);

    type("\x1B[H\x1B]0;a title; with [31m\x07""a"); // texts are not shown
    type("\x1B]2;another\x1B\\b\x1BPtext\x1B\\c\x1B]Rd\x1B]P0123456e\x1B%Gf\x1B#8g");
    CHECK(shows("abcdefg|||"));
    type("\r\x1B]0;");
    for (int i = 0; i < 500; i++) {
        type("long");
    }
    type("\x07h"); CHECK(shows("hbcdefg|||"));
    type("\x1B[");
    for (int i = 0; i < 100; i++) {
        type("1;");
    }
    CHECK(input.screen.length == 0 || input.screen.length <= sizeof(input.screen.command) + 1);
}

static void test_second_screen() {
    start(6, 3);
    type("ab\ncd\x1B[?1049h");
    CHECK(shows("||") && blocks_used == 1);
    type("\x1B[Hxyz\x1B[?1049h"); CHECK(shows("xyz||") && blocks_used == 1);
    type("\x1B[31m\x1B[?1049l"); CHECK(shows("ab|cd|") && is_at(2, 1) && blocks_used == 0);
    type("\x1B[?1049l"); CHECK(shows("ab|cd|"));

    // smaller and bigger meanwhile
    type("\x1B[3;1Hef\x1B[?1049hx");
    console.rows = 2;
    console.column = console.row = 0;
    type("\x1B[?1049l"); CHECK(shows("cd|ef") && is_at(2, 1));
    type("\x1B[?1049hx");
    console.rows = 4;
    type("\x1B[2J\x1B[?1049l"); CHECK(shows("cd|ef||") && is_at(2, 1));

    // a program that doesn't clean up
    type("\x1B[?47h\x1B[32mbad");
    linux_screen_end(&input.screen);
    CHECK(shows("cd|ef||") && blocks_used == 0);

    is_memory_full = true;
    type("\x1B[?1049h\x1B[?1049l");
    is_memory_full = false;
    CHECK(shows("cd|ef||") && blocks_used == 0);
}

// Any bytes must be harmless. Commands are more likely here than in really random ones.
static void test_random() {
    static const char pieces[] = "0123456789;;;?[[[]()hlmrHJKLMPXST@ABCDEFGdfnsucx \n\r\t\b\x0E\x0F\x07";

    srand(1);
    for (int round = 0; round < RANDOM_ROUNDS; round++) {
        start(1 + rand() % CONSOLE_MAX_COLUMNS, 1 + rand() % CONSOLE_MAX_ROWS);
        for (int i = 0; i < 2000; i++) {
            int kind = rand() % 10;
            uint8_t byte = kind < 2 ? 27 : kind < 9 ? pieces[rand() % (sizeof(pieces) - 1)] : rand() & 0xFF;

            linux_screen_write(&input, byte);
            if (rand() % 400 == 0) {
                console.columns = 1 + rand() % CONSOLE_MAX_COLUMNS;
                console.rows = 1 + rand() % CONSOLE_MAX_ROWS;
                console.column = rand() % console.columns;
                console.row = rand() % console.rows;
            }
        }
        CHECK(input.typed_end <= LINUX_LINE_SIZE && blocks_used <= 1);
    }
    linux_screen_end(&input.screen);
    CHECK(blocks_used == 0);
}

int main() {
    console.columns = console.rows = 1;
    console.cells = console.memory;
    test_text();
    test_moving();
    test_erasing();
    test_inserting();
    test_region();
    test_colors();
    test_letters();
    test_others();
    test_second_screen();
    test_random();
    printf("All screen tests passed.\n");
    return 0;
}
