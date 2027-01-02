// Tests for the window of Fluffchat, with a pretend computer and server. Runs on the build machine: make test
// With the name of a folder, it also saves pictures of the window there.
#define main fluffchat_main
#include "../programs/packages/fluffchat.c"
#undef main

#include "../programs/lib/room.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        fflush(stdout); \
        _Exit(1); \
    } \
} while (0)

char* strstr(const char* text, const char* find);

// ---- A pretend computer ----

#define CONNECTION 5
static int columns_now = 80, rows_now = 25;
static uint64_t click, now = 1000;
static int keys[3000], num_keys, next_key, idle;
static jmp_buf over;
static int connect_result = CONNECTION;
static char connected_to[200];
static bool is_open, is_closed_there, has_date = true, cant_write;
static uint8_t incoming[20000], sent[20000];
static size_t num_incoming, num_sent, most_at_once = 20000;
static char settings[2000];
static size_t settings_used;
static bool has_settings;
static const char* copied = "";
static uint32_t* shown;
static const char* folder;

static uint8_t memory[40 << 20];
static size_t memory_used;
void* memory_grow(size_t size) {
    size = (size + 4095) / 4096 * 4096;
    if (size > sizeof(memory) - memory_used) return NULL;
    memory_used += size;
    return memory + memory_used - size;
}
uint64_t time_ms() { return now; }
void print(const char* text) { printf("%s", text); }
__attribute__((noreturn)) void exit(int code) { (void) code; CHECK(!"exit"); _Exit(1); }
bool picture_is_name(const char* text) { (void) text; return false; }

// When no keys are left, give the program some time, and then stop it.
static int give_key(bool can_wait) {
    if (next_key < num_keys) return keys[next_key++];
    CHECK(can_wait); // otherwise it asks something that the test didn't expect
    now += 50;
    if (idle-- == 0) longjmp(over, 1);
    return 0;
}

int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    switch (number) {
        case 18: return 0;
        case 20: case 21: return columns_now | rows_now << 16;
        case 22: return give_key(false);
        case 24:
            if (c == 0) return 0;
            free(shown);
            shown = malloc(columns_now * 8 * rows_now * 16 * 4);
            memcpy(shown, (void*) a, columns_now * 8 * rows_now * 16 * 4);
            return 0;
        case 25: return click;
        case 26: return 1920 | 1280 << 16;
        case 29: snprintf((char*) b, c, "hd0:/home/kety"); return 0;
        case 38:
            CHECK(!is_open && b == 5002);
            snprintf(connected_to, sizeof(connected_to), "%s", (char*) a);
            is_open = connect_result >= 0;
            return connect_result;
        case 41: CHECK(is_open && *(int*) a == CONNECTION && c == 0); return num_incoming > 0 || is_closed_there ? 0 : 1;
        case 54: return 0;
        case 58: return give_key(true);
        case 65:
            if (a != CLIPBOARD_TEXT) return 0;
            memcpy((void*) b, copied, strlen(copied) < c ? strlen(copied) : c);
            return strlen(copied);
        case 71:
            if (!has_date) return -53;
            *(struct Date*) a = (struct Date) { 2027, 1, 2, 9, 5, 7, 6 };
            return 0;
    }
    printf("call %d\n", (int) number);
    CHECK(!"a system call");
    return 0;
}

int file_open(const char* path) { CHECK(strstr(path, "/fluffchat.txt") != NULL); settings_used = 0; return has_settings ? 3 : -1; }
int file_create(const char* path) { CHECK(strstr(path, "/fluffchat.txt") != NULL); return 4; }
int file_remove(const char* path) { (void) path; has_settings = false; return 0; }
int64_t file_read(int file, void* data, size_t size) {
    if (file == 3) { size_t left = strlen(settings) - settings_used; size = size < left ? size : left; memcpy(data, settings + settings_used, size); settings_used += size; return size; }
    CHECK(file == CONNECTION && is_open);
    size = size < num_incoming ? size : num_incoming;
    size = size < most_at_once ? size : most_at_once;
    memcpy(data, incoming, size);
    num_incoming -= size;
    memmove(incoming, incoming + size, num_incoming);
    return size;
}
int64_t file_write(int file, const void* data, size_t size) {
    if (file == 4) { memcpy(settings, data, size); settings[size] = '\0'; has_settings = true; return size; }
    CHECK(file == CONNECTION && is_open);
    if (cant_write) return -64;
    memcpy(sent + num_sent, data, size);
    num_sent += size;
    return size;
}
int file_close(int file) { if (file == CONNECTION) { CHECK(is_open); is_open = false; } return 0; }

// ---- Using it ----

static void press(int key) { keys[num_keys++] = key; }
static void write_keys(const char* text) { while (*text != '\0') press(*text++); }

static void start_again() {
    server[0] = name[0] = entry[0] = '\0';
    connection = -1;
    num_lines = first_line = rows_up = 0;
    cursor = num_arrived = num_incoming = num_sent = memory_used = 0;
    is_open = is_closed_there = cant_write = false;
    num_keys = next_key = 0;
    connect_result = CONNECTION;
    most_at_once = 20000;
    room_reset(0);
}

static void run_program(int argc, char** argv) {
    idle = 60; // 3 seconds
    if (setjmp(over) == 0) fluffchat_main(argc, argv);
}

static void go_on() { // after run_program, with the same connection and lines
    idle = 60;
    if (setjmp(over) == 0) {
        while (true) {
            draw(); paint_show();
            int key;
            do { key = paint_read_key_within(LOOK_TIME); } while (!look_for_messages() && key == 0);
            handle_key(key);
        }
    }
}

static void arrive(const char* who, const char* text) {
    num_incoming += message_make(incoming + num_incoming, "02/01/2027 19:40", who, text);
}
static const char* last_line(int back) { CHECK(num_lines > back); return get_line(num_lines - 1 - back); }
static bool is_line(int back, const char* text) { return strcmp(last_line(back), text) == 0; }

static void save_picture(const char* file_name) { // a simple picture file (PPM)
    char to[300];
    if (folder == NULL) return;
    snprintf(to, sizeof(to), "%s/%s.ppm", folder, file_name);
    FILE* file = fopen(to, "wb");
    fprintf(file, "P6 %d %d 255\n", columns_now * 8, rows_now * 16);
    for (int i = 0; i < columns_now * 8 * rows_now * 16; i++) {
        uint8_t color[3] = { shown[i] >> 16, shown[i] >> 8, shown[i] };
        fwrite(color, 1, 3, file);
    }
    fclose(file);
}

static char* no_words[] = { "fluffchat" };
static char* words[] = { "fluffchat", "localhost", "kety" };

static void test_first_time() {
    uint8_t expected[MESSAGE_SIZE];
    start_again();
    write_keys(" 10.0.2.2 \nkety\n\nhelo"); press(KEY_LEFT); write_keys("l"); press(KEY_END); write_keys("!\n\n");
    run_program(1, no_words);
    CHECK(strcmp(connected_to, "10.0.2.2") == 0);
    CHECK(strstr(settings, "server 10.0.2.2\n") != NULL && strstr(settings, "name kety\n") != NULL && strstr(settings, "key:") == NULL);
    size_t size = message_make(expected, "02/01/2027 09:05", "kety", "hello!");
    CHECK(num_sent == size && memcmp(sent, expected, size) == 0); // and nothing for the empty one
    CHECK(entry[0] == '\0');
    // the next time it remembers
    start_again();
    run_program(1, no_words);
    CHECK(strcmp(connected_to, "10.0.2.2") == 0 && strcmp(name, "kety") == 0 && is_open);
}

static void test_messages() {
    start_again();
    arrive("kety", "hi!"); arrive("folf", "hello"); arrive("fox", "");
    run_program(3, words);
    CHECK(is_line(2, "02/01/2027 19:40 kety: hi!") && is_line(1, "02/01/2027 19:40 folf: hello") && is_line(0, "02/01/2027 19:40 fox: "));
    // in small pieces
    most_at_once = 7;
    arrive("kety", "this comes in many pieces"); arrive("folf", "so does this");
    go_on();
    CHECK(is_line(1, "02/01/2027 19:40 kety: this comes in many pieces") && is_line(0, "02/01/2027 19:40 folf: so does this"));
    save_picture("fluffchat");
    // nonsense doesn't stop what comes after it
    memcpy(incoming, "what is this", 12); num_incoming = 12;
    go_on();
    CHECK(strstr(last_line(0), "can't be read") != NULL);
    arrive("kety", "still here");
    go_on();
    CHECK(is_line(0, "02/01/2027 19:40 kety: still here"));
}

static void test_problems() {
    start_again();
    connect_result = -110;
    run_program(3, words);
    CHECK(strstr(last_line(0), "no Fluffchat server") != NULL);
    write_keys("hi\n"); // can't be sent, so it stays
    go_on();
    CHECK(strcmp(entry, "hi") == 0 && num_sent == 0);
    connect_result = CONNECTION;
    click = (columns_now - 5) | 0 << 16;
    press(KEY_CLICK); write_keys("\n\n\n"); // Connect, with the same server, name and key
    press('\n');
    go_on();
    CHECK(is_open && num_sent > 0 && entry[0] == '\0');
    is_closed_there = true;
    go_on();
    CHECK(!is_open && connection < 0 && strstr(last_line(0), "is gone") != NULL);
    save_picture("fluffchat_gone");
    start_again();
    cant_write = true;
    write_keys("hi\n");
    run_program(3, words);
    CHECK(!is_open && strcmp(entry, "hi") == 0);
    // an older Folf-OS
    uint8_t expected[MESSAGE_SIZE];
    start_again();
    has_date = false;
    write_keys("hi\n");
    run_program(3, words);
    has_date = true;
    CHECK(num_sent == message_make(expected, "", "kety", "hi") && memcmp(sent, expected, num_sent) == 0);
}

static void clear_entry() { for (int i = 0; i < 60; i++) press('\b'); }

static void test_keys() {
    uint8_t expected[MESSAGE_SIZE];
    has_settings = false;
    start_again();
    write_keys("one.example\nkety\n"); clear_entry(); write_keys("abc\n\n"); // too short, and OK
    write_keys("d secret\nhi\n");
    run_program(1, no_words);
    CHECK(strcmp(key_text, "abcd secret") == 0 && strstr(settings, "key:one.example abcd secret\n") != NULL);
    message_start("abcd secret");
    CHECK(num_sent == message_make(expected, "02/01/2027 09:05", "kety", "hi") && memcmp(sent, expected, num_sent) == 0);
    CHECK(strstr(get_line(1), "own key") != NULL);
    save_picture("fluffchat_key");
    // another server starts with the usual key, and the first one keeps its own
    click = (columns_now - 5) | 0 << 16;
    press(KEY_CLICK); clear_entry(); write_keys("two.example\n\n\n");
    go_on();
    CHECK(strcmp(server, "two.example") == 0 && strcmp(key_text, MESSAGE_USUAL_KEY) == 0);
    CHECK(strstr(settings, "key:one.example abcd secret\n") != NULL && strstr(settings, "key:two") == NULL);
    press(KEY_CLICK); clear_entry(); write_keys("one.example\n\n\n");
    go_on();
    CHECK(strcmp(key_text, "abcd secret") == 0);
    // also after starting again, and from the command line
    start_again();
    run_program(1, no_words);
    CHECK(strcmp(key_text, "abcd secret") == 0);
    start_again();
    run_program(3, words);
    CHECK(strcmp(server, "localhost") == 0 && strcmp(key_text, MESSAGE_USUAL_KEY) == 0);
    // someone with another key
    message_start("something else");
    arrive("fox", "hi");
    message_start(key_text);
    go_on();
    CHECK(strstr(last_line(0), "another key") != NULL);
    has_settings = false;
}

static void test_scrolling() {
    char text[MESSAGE_TEXT_SIZE];
    start_again();
    run_program(3, words);
    for (int i = 0; i < 1000; i++) {
        sprintf(text, "%d %.*s", i, i * 7 % 600, "");
        for (int j = strlen(text); j < i * 7 % 600; j++) text[j] = j % 9 == 0 ? ' ' : 'w', text[j + 1] = '\0';
        arrive("kety", text);
        if (i % 10 == 9) go_on();
    }
    CHECK(num_lines == NUM_LINES && rows_up == 0);
    press(KEY_PAGE_UP);
    go_on();
    CHECK(rows_up == rows_shown() - 1);
    save_picture("fluffchat_long");
    int before = rows_up;
    arrive("kety", "new");
    go_on();
    CHECK(rows_up == before + 1);
    for (int i = 0; i < 2000; i++) press(KEY_WHEEL_UP);
    go_on();
    int total = 0;
    for (int i = 0; i < num_lines; i++) total += count_rows(get_line(i));
    CHECK(rows_up == total - rows_shown());
    press(KEY_CHANGED); columns_now = 160; rows_now = 64;
    go_on();
    press(KEY_CHANGED); columns_now = 12; rows_now = 5;
    go_on();
    press(KEY_CHANGED); columns_now = 80; rows_now = 25;
    go_on();
    for (int i = 0; i < 900; i++) press(KEY_PAGE_DOWN);
    go_on();
    CHECK(rows_up == 0);
}

static void test_typing() {
    start_again();
    for (int i = 0; i < 1000; i++) press('a' + i % 26);
    run_program(3, words);
    CHECK(strlen(entry) == MESSAGE_TEXT_SIZE - 1);
    press('\n');
    go_on();
    CHECK(num_sent > 900 && num_sent <= MESSAGE_SIZE);
    copied = "two\nlines\x01";
    press(KEY_PASTE); press(KEY_HOME); press(KEY_DELETE); press('\b');
    go_on();
    CHECK(strcmp(entry, "wo lines") == 0 && cursor == 0);
}

int main(int argc, char** argv) {
    folder = argc > 1 ? argv[1] : NULL;
    test_first_time();
    test_messages();
    test_problems();
    test_keys();
    test_scrolling();
    test_typing();
    printf("fluffchat window: ok\n");
    return 0;
}
