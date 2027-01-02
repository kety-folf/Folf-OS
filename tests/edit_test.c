// Tests for the text editor, with a pretend computer. Runs on the build machine: make test
// With the name of a folder, it also saves pictures of the window there.
#define main edit_main
#include "../programs/built_in/edit.c"
#undef main

#include <pthread.h>
#include <semaphore.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        fflush(stdout); \
        _Exit(1); \
    } \
} while (0)

char* strstr(const char* text, const char* find);
char* strcpy(char* to, const char* from);
extern int64_t clipboard_call_put(uint64_t kind, uint64_t address, uint64_t size);
extern int64_t clipboard_call_get(uint64_t kind, uint64_t address, uint64_t room);

// ---- A pretend computer ----

static int columns_now = 80, rows_now = 25;
static uint64_t click;
static bool is_shift, is_ctrl;
static uint64_t asked;
static int keys[400], num_keys, next_key;
static jmp_buf over;

// The editor runs in its own thread, which waits while the tests look.
static sem_t tester;
static sem_t* editor; // a new one for each start: the thread before it waits forever
static void let_tester_go_on() { sem_t* mine = editor; sem_post(&tester); sem_wait(mine); }
static int random_keys;
static uint32_t* shown;
static const char* folder;

static uint8_t memory[40 << 20];
static size_t memory_used, memory_most = sizeof(memory);
void* memory_grow(size_t size) {
    size = (size + 4095) / 4096 * 4096;
    if (size > memory_most - memory_used) return NULL;
    memory_used += size;
    return memory + memory_used - size;
}
void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* data) { free(data); }
bool user_memory_check(uint64_t address, uint64_t size, bool is_written) { (void) size; (void) is_written; return address != 0; }

static void save_picture(const char* name) { // a simple picture file (PPM)
    char to[300];
    if (folder == NULL) return;
    snprintf(to, sizeof(to), "%s/%s.ppm", folder, name);
    FILE* file = fopen(to, "wb");
    fprintf(file, "P6 %d %d 255\n", columns_now * 8, rows_now * 16);
    for (int i = 0; i < columns_now * 8 * rows_now * 16; i++) {
        uint8_t color[3] = { shown[i] >> 16, shown[i] >> 8, shown[i] };
        fwrite(color, 1, 3, file);
    }
    fclose(file);
}

static int random_key() {
    static const int some[] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_PAGE_UP, KEY_PAGE_DOWN, '\n', '\b', '\b', KEY_DELETE, '\t', 'a', 'b', ' ',
        3, 22, 24, 22, 26, 26, 25, 1, 6, 7, 27, KEY_WHEEL_UP, KEY_WHEEL_DOWN, KEY_HELD, KEY_LET_GO, KEY_ASK_CLOSE, KEY_DROP, 14, 15, 19, KEY_BACK_TAB };
    if (random_keys == 1) { random_keys = 0; let_tester_go_on(); return KEY_ESCAPE; }
    random_keys--;
    static bool is_emptying; // copies of copies would get huge
    if (is_emptying) { is_emptying = false; return KEY_DELETE; }
    if (buffer_size > 50000) { is_emptying = true; return 1; }
    is_shift = rand() % 3 == 0; is_ctrl = rand() % 6 == 0;
    click = rand() % columns_now | (uint64_t) (rand() % rows_now) << 16 | (rand() % 4 == 0 ? 1ull << 33 : 0);
    if (rand() % 60 == 0) { columns_now = 40 + rand() % 121; rows_now = 12 + rand() % 53; return KEY_CHANGED; }
    return rand() % 4 == 0 ? KEY_CLICK : some[rand() % (sizeof(some) / sizeof(some[0]))];
}

static int give_key() {
    if (random_keys > 0) return random_key();
    while (next_key == num_keys) { num_keys = next_key = 0; let_tester_go_on(); if (random_keys > 0) return random_key(); }
    return keys[next_key++];
}

int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    switch (number) {
        case 18: return a == KEY_SHIFT ? is_shift : a == KEY_CTRL ? is_ctrl : 0;
        case 20: case 21: return columns_now | rows_now << 16;
        case 22: return give_key();
        case 24:
            if (c == 0 || random_keys > 0) return 0;
            free(shown);
            shown = malloc(columns_now * 8 * rows_now * 16 * 4);
            memcpy(shown, (void*) a, columns_now * 8 * rows_now * 16 * 4);
            return 0;
        case 25: return click;
        case 26: return 1920 | 1280 << 16;
        case 29: {
            const char* name = (void*) a;
            char full[600];
            if (name == NULL) name = "";
            snprintf(full, sizeof(full), "%s%s", strstr(name, ":") != NULL ? "" : name[0] == '/' ? "hd0:" : "hd0:/home/kety/", name);
            if (strlen(full) >= c) return -54;
            strcpy((char*) b, full);
            return 0;
        }
        case 54: asked = a; return 0;
        case 64: return clipboard_call_put(a, b, c);
        case 65: return clipboard_call_get(a, b, c);
    }
    printf("call %d\n", (int) number);
    CHECK(!"a system call");
    return 0;
}

// Files: only the newest counts, and a full disk happens
static struct { char name[300]; uint8_t* data; size_t size; } real[8];
static struct { int number; size_t place; uint8_t* data; size_t size; } opened;
static bool is_full;
static int find_file(const char* name) { for (int i = 0; i < 8; i++) if (strcmp(real[i].name, name) == 0) return i; return -1; }
int file_open(const char* name) {
    if (strstr(name, "secret") != NULL) return -11;
    opened.number = find_file(name); opened.place = 0;
    return opened.number < 0 ? -1 : 3;
}
int file_create(const char* name) {
    if (strstr(name, "secret") != NULL) return -11;
    opened.number = find_file(name);
    if (opened.number < 0) { opened.number = find_file(""); CHECK(opened.number >= 0); }
    opened.data = NULL; opened.size = 0;
    strcpy(real[opened.number].name, name);
    return 4;
}
int64_t file_read(int file, void* data, size_t size) {
    CHECK(file == 3);
    size_t left_over = real[opened.number].size - opened.place;
    size = size < left_over ? size : left_over;
    if (size > 0) memcpy(data, real[opened.number].data + opened.place, size);
    opened.place += size;
    return size;
}
int64_t file_write(int file, const void* data, size_t size) {
    CHECK(file == 4 && size > 0);
    if (is_full) return -8;
    opened.data = realloc(opened.data, opened.size + size);
    memcpy(opened.data + opened.size, data, size);
    opened.size += size;
    return size;
}
int file_close(int file) {
    if (file == 4 && !is_full) { free(real[opened.number].data); real[opened.number].data = opened.data; real[opened.number].size = opened.size; }
    return 0;
}
static void put_file(const char* name, const void* data, size_t size) {
    int number = find_file(name) >= 0 ? find_file(name) : find_file("");
    strcpy(real[number].name, name);
    free(real[number].data);
    real[number].data = malloc(size + 1); memcpy(real[number].data, data, size); real[number].size = size;
}
static bool is_file(const char* name, const char* data) {
    int number = find_file(name);
    return number >= 0 && real[number].size == strlen(data) && memcmp(real[number].data, data, strlen(data)) == 0;
}

bool picture_is_name(const char* name) { (void) name; return false; }
void sleep_ms(uint64_t time) { (void) time; }
void print(const char* text) { printf("%s", text); }
static int ended = -1;
__attribute__((noreturn)) void exit(int code) { ended = code; let_tester_go_on(); longjmp(over, 1); }

// ---- Using the editor ----

static char* words[2] = { "edit" };

static void* run(void* data) {
    (void) data;
    if (setjmp(over) == 0) edit_main(words[1] != NULL ? 2 : 1, words);
    while (true) { // the same as in main, for when it ended
        ask_for_keys(); draw(); paint_show();
        int key = paint_read_key();
        if (key != KEY_CHANGED) message[0] = '\0';
        if (!handle_mouse(key)) { held_key = 0; handle_key(key); show_cursor(); }
    }
    return NULL;
}

// Until all keys are used
static void go_on() { sem_post(editor); sem_wait(&tester); }

static void start(const char* name) {
    pthread_t thread;
    words[1] = (char*) name;
    room_reset(0);
    ended = -1; asked = 0; message[0] = '\0'; path[0] = '\0'; wanted[0] = '\0';
    editor = malloc(sizeof(sem_t));
    sem_init(editor, 0, 0);
    pthread_create(&thread, NULL, run, NULL);
    sem_wait(&tester);
}
static void press(int key) { keys[num_keys++] = key; go_on(); }
static void type(const char* text) { while (*text) keys[num_keys++] = (uint8_t) *text++; go_on(); }
static void click_at(int column, int row, uint64_t kind) { click = column | (uint64_t) row << 16 | kind; press(KEY_CLICK); }
static void hold_at(int column, int row) { click = column | (uint64_t) row << 16 | 1ull << 34; press(KEY_HELD); }
static void with_shift(int key) { is_shift = true; press(key); is_shift = false; }
static void with_ctrl(int key) { is_ctrl = true; press(key); is_ctrl = false; }

static bool is_text(const char* text) {
    bool is = buffer_size == strlen(text) && memcmp(buffer_text, text, buffer_size) == 0;
    if (!is) printf("text: \"%.*s\"\n", (int) (buffer_size < 300 ? buffer_size : 300), buffer_text);
    return is;
}
static bool is_copied(const char* text) {
    char found[300];
    return clipboard_get(CLIPBOARD_TEXT, found, sizeof(found)) == (int64_t) strlen(text) && memcmp(found, text, strlen(text)) == 0;
}

// Everything that is known about places must fit the text.
static void check_state() {
    CHECK(cursor <= buffer_size && top <= buffer_size && mark <= (int64_t) buffer_size && left >= 0);
    CHECK(buffer_lines == 1 + buffer_count_lines(0, buffer_size));
    CHECK(cursor_line == buffer_count_lines(0, cursor) && top_line == buffer_count_lines(0, top));
}

static void test_typing() {
    start(NULL);
    CHECK(path[0] == '\0' && buffer_is_saved() && !(asked & ASK_CLOSE));
    type("Hello foxes\n\tone\ntwo");
    CHECK(is_text("Hello foxes\n\tone\n\ttwo") && cursor_line == 2 && column_of(cursor) == 7 && (asked & ASK_CLOSE));
    save_picture("typed");
    press(26); CHECK(is_text("Hello foxes\n\tone")); press(26); CHECK(is_text("Hello foxes")); press(26); CHECK(is_text("") && buffer_is_saved() && !(asked & ASK_CLOSE));
    press(26); press(25); press(25); press(25); press(25); CHECK(is_text("Hello foxes\n\tone\n\ttwo"));
    press('\b'); press('\b'); press('\b'); CHECK(is_text("Hello foxes\n\tone\n\t")); press(26); CHECK(is_text("Hello foxes\n\tone\n\ttwo") && cursor == buffer_size);
    press(25); type("2"); press(25); CHECK(is_text("Hello foxes\n\tone\n\t2")); // nothing to redo any more

    with_ctrl(KEY_HOME); CHECK(cursor == 0 && cursor_line == 0);
    with_ctrl(KEY_RIGHT); CHECK(cursor == 6);
    with_shift(KEY_END); press(24); CHECK(is_text("Hello \n\tone\n\t2") && is_copied("foxes"));
    press(22); press(22); CHECK(is_text("Hello foxesfoxes\n\tone\n\t2"));
    with_shift(KEY_LEFT); with_shift(KEY_LEFT); press(3); CHECK(is_copied("es")); press(KEY_LEFT); CHECK(cursor == 14 && mark < 0);
    press(KEY_DELETE); press(KEY_DELETE); CHECK(is_text("Hello foxesfox\n\tone\n\t2")); press(26); CHECK(is_text("Hello foxesfoxes\n\tone\n\t2"));
    press(KEY_DOWN); CHECK(cursor_line == 1); press(KEY_UP); CHECK(cursor_line == 0);
    press(1); type("x"); CHECK(is_text("x")); press(26); CHECK(is_text("Hello foxesfoxes\n\tone\n\t2"));
    check_state();
}

static void test_mouse() {
    put_file("hd0:/a.txt", "first line\r\nsecond line\r\n\r\nlast \xC3\xA4 one", 38);
    start("/a.txt");
    CHECK(strcmp(path, "hd0:/a.txt") == 0 && buffer_lines == 4 && buffer_is_saved());
    click_at(1 + 4, 3, 0); CHECK(cursor == 16 && cursor_line == 1); press(KEY_LET_GO);
    click_at(1 + 4, 3, 1ull << 33); CHECK(marked_start() == 12 && marked_end() == 18); save_picture("word");
    click_at(1, 2, 0); hold_at(30, 2); hold_at(3, 3); CHECK(mark == 0 && cursor == 14); press(3); CHECK(is_copied("first line\r\nse"));
    press(KEY_LET_GO); CHECK(is_marked());
    click_at(60, 20, 0); CHECK(cursor == buffer_size); // below the end
    press(KEY_HOME); for (int i = 0; i < 6; i++) press(KEY_RIGHT);
    CHECK(buffer_text[cursor] == ' ' && column_of(cursor) == 6); press('\b'); CHECK(buffer_size == 36); press(26); // one letter of 2 bytes
    press(KEY_UP); press(KEY_UP); press(KEY_END); press('\n'); CHECK(buffer_lines == 5 && memcmp(buffer_text + 12, "second line\r\n\r\n\r\n", 17) == 0);
    press('\b'); CHECK(buffer_size == 38);
    click_at(13 + 1, 0, 0); // Save
    CHECK(buffer_is_saved() && strcmp(message, "Saved.") == 0);
    check_state();
}

static void test_files() {
    put_file("hd0:/home/kety/b.txt", "old", 3);
    start("new.txt");
    CHECK(strcmp(path, "hd0:/home/kety/new.txt") == 0 && find_file(path) < 0 && strcmp(message, "A new file.") == 0);
    type("abc"); press(19); CHECK(is_file("hd0:/home/kety/new.txt", "abc") && buffer_is_saved());
    type("d"); is_full = true; press(19); save_picture("full"); press('\n'); is_full = false;
    CHECK(is_file("hd0:/home/kety/new.txt", "abc") && !buffer_is_saved() && is_text("abcd"));

    // closing asks
    press(KEY_ASK_CLOSE); save_picture("close"); CHECK(ended < 0);
    press(KEY_ESCAPE); CHECK(ended < 0 && is_text("abcd"));
    keys[num_keys++] = KEY_ASK_CLOSE; keys[num_keys++] = KEY_RIGHT; press('\n'); CHECK(ended == 0 && is_file("hd0:/home/kety/new.txt", "abc"));
    ended = -1; keys[num_keys++] = KEY_ASK_CLOSE; press('\n'); CHECK(ended == 0 && is_file("hd0:/home/kety/new.txt", "abcd"));

    // another name, and one that exists already
    start(NULL); type("text");
    keys[num_keys++] = 19; type("c.txt\n"); save_picture("as"); CHECK(is_file("hd0:/home/kety/c.txt", "text") && strcmp(path, "hd0:/home/kety/c.txt") == 0);
    type("s"); keys[num_keys++] = 14; keys[num_keys++] = KEY_RIGHT; press('\n'); CHECK(is_text("") && path[0] == '\0');
    type("x"); keys[num_keys++] = 19; type("b.txt\n"); CHECK(is_file("hd0:/home/kety/b.txt", "old"));
    press(KEY_ESCAPE); CHECK(path[0] == '\0');
    keys[num_keys++] = 19; keys[num_keys++] = 'b'; type(".txt\n\n"); CHECK(is_file("hd0:/home/kety/b.txt", "x"));
    start("/secret"); keys[num_keys++] = '\n'; go_on(); CHECK(path[0] == '\0');
    start(NULL); type("x"); keys[num_keys++] = 19; type("/secret\n"); press('\n'); CHECK(path[0] == '\0' && !buffer_is_saved());

    // dropped on the window
    static const char files[] = "\0hd0:/home/kety\0" "c.txt\0other";
    start(NULL); clipboard_put(CLIPBOARD_DRAGGED, files, sizeof(files)); press(KEY_DROP);
    CHECK(strcmp(path, "hd0:/home/kety/c.txt") == 0 && is_text("text"));
    static const char directory[] = "\0hd0:/\0" "home/";
    clipboard_put(CLIPBOARD_DRAGGED, directory, sizeof(directory)); press(KEY_DROP); press('\n'); CHECK(is_text("text"));

    // finding
    put_file("hd0:/f", "one two ONE two one", 19); start("/f");
    keys[num_keys++] = 6; type("one\n"); CHECK(marked_start() == 0 && marked_end() == 3);
    press(7); CHECK(marked_start() == 8); press(7); CHECK(marked_start() == 16); press(7); CHECK(marked_start() == 0);
    keys[num_keys++] = 6; type("q\n"); CHECK(strcmp(message, "Not found.") == 0);
    for (int i = 0; i < 6; i++) keys[num_keys++] = i < 5 ? '\b' : 22;
}

static void test_big() {
    size_t size = 9 << 20;
    uint8_t* data = malloc(size);
    for (size_t i = 0; i < size; i++) data[i] = i % 61 == 60 ? '\n' : 'a' + i % 26;
    put_file("hd0:/big", data, size);
    num_keys = 0; start("/big");
    CHECK(buffer_size == size && buffer_lines == (int) (size / 61) + 1);
    with_ctrl(KEY_END); CHECK(cursor == size && top_line > 0); check_state();
    press(KEY_PAGE_UP); press(KEY_WHEEL_UP); save_picture("big"); check_state();
    click_at(79, 2, 0); CHECK(top == 0); hold_at(70, 24); CHECK(top_line > buffer_lines - 30); hold_at(79, 12); check_state();
    if (folder != NULL) printf("%d ms big\n", (int) (clock() / 1000));
    press(1); press(24); CHECK(size > (4u << 20) ? buffer_size == size : buffer_size == 0); // more than fits there
    press('\n'); press(1); press(KEY_DELETE); CHECK(buffer_size == 0 && !buffer_is_saved() && !buffer_can_undo());
    size = 17 << 20; data = realloc(data, size); memset(data, 'x', size); put_file("hd0:/big", data, size);
    start("/big"); press('\n'); CHECK(buffer_size == 0 && path[0] == '\0');
    memory_most = memory_used; clipboard_put(CLIPBOARD_TEXT, data, 4 << 20);
    for (int i = 0; i < 12; i++) press(22);
    press('\n'); memory_most = sizeof(memory); check_state();
    free(data); put_file("hd0:/big", "", 0);
}

// The buffer against a simple one that keeps every state
static void test_undo() {
    static char states[3000][400];
    static size_t sizes[3000];
    for (int round = 0; round < 60; round++) {
        int now = 0, last = 0;
        buffer_start(); sizes[0] = 0;
        for (int i = 0; i < 2500; i++) {
            int what = rand() % 10;
            if (what < 2 && buffer_can_undo()) { CHECK(now > 0 && buffer_undo() >= 0); now--; }
            else if (what == 2 && buffer_can_redo()) { CHECK(now < last && buffer_redo() >= 0); now++; }
            else {
                uint8_t added[40];
                size_t place = rand() % (buffer_size + 1), rest = buffer_size - place;
                size_t removed = rest > 0 && rand() % 2 ? rand() % (rest < 50 ? rest + 1 : 50) : 0, size = rand() % 40;
                if (buffer_size - removed + size > 400) size = 0;
                if (size + removed == 0) continue;
                for (size_t j = 0; j < size; j++) added[j] = "ab\n"[rand() % 3];
                buffer_end_step();
                CHECK(buffer_change(place, removed, added, size));
                last = ++now; CHECK(!buffer_can_redo());
                memcpy(states[now], buffer_text, buffer_size); sizes[now] = buffer_size;
            }
            CHECK(buffer_size == sizes[now] && memcmp(buffer_text, states[now], buffer_size) == 0);
            CHECK(buffer_lines == 1 + buffer_count_lines(0, buffer_size) && buffer_is_saved() == (now == 0));
        }
    }
    // more changes than it remembers: then the oldest can't be undone
    buffer_start();
    for (int i = 0; i < 9000; i++) { buffer_end_step(); CHECK(buffer_change(0, 0, (const uint8_t*) "ab", 2)); }
    int count = 0;
    while (buffer_undo() >= 0) count++;
    CHECK(count >= 3000 && count < 4001 && buffer_size == (size_t) (9000 - count) * 2 && !buffer_is_saved());
    while (buffer_redo() >= 0) {}
    CHECK(buffer_size == 18000);
    static uint8_t much[300000];
    for (int i = 0; i < 9; i++) { buffer_end_step(); CHECK(buffer_change(5, 0, much, sizeof(much))); }
    for (count = 0; buffer_undo() >= 0; count++) {}
    CHECK(count == 3 && buffer_size == 18000 + 6 * sizeof(much));
}

int main(int argc, char** argv) {
    folder = argc > 1 ? argv[1] : NULL;
    setvbuf(stdout, NULL, _IOLBF, 0);
    srand(argc > 2 ? atoi(argv[2]) : 1);
    sem_init(&tester, 0, 0);
    test_typing();
    test_mouse();
    test_files();
    if (folder != NULL) printf("%d ms files\n", (int) (clock() / 1000));
    test_big();
    if (folder != NULL) printf("%d ms undo\n", (int) (clock() / 1000));
    test_undo();

    for (int i = 0; i < 10; i++) {
        uint8_t data[3000];
        size_t size = rand() % sizeof(data);
        for (size_t j = 0; j < size; j++) data[j] = i % 2 ? "ab \n\t\r"[rand() % 6] : rand();
        put_file("hd0:/r", data, size);
        for (int j = 0; j < 8; j++) if (strcmp(real[j].name, "hd0:/r") != 0) real[j].name[0] = '\0';
        columns_now = 80; rows_now = 25; num_keys = 0;
        start("/r");
        if (folder != NULL) printf("%d ms round %d\n", (int) (clock() / 1000), i);
        random_keys = argc > 2 ? 1500 : 400;
        while (random_keys > 0) { go_on(); if (random_keys > 0) ended = -1; }
        // it may have stopped in the middle of something, but never with a wrong number
        check_state();
    }
    printf("All tests of the text editor passed\n");
    fflush(stdout);
    _Exit(0);
}
