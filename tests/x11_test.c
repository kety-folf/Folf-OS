// Tests for the X11 server, with real requests. Runs on the build machine: make test
// x11_test <first> <count> tries more random ones.
#define _GNU_SOURCE
#include "x11_test.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        fflush(stdout); \
        if (server_process > 0) kill(server_process, SIGKILL); \
        _exit(1); \
    } \
} while (0)

static pid_t server_process;
static int events[2]; // what happens to the windows, for the server

// ---- What the server uses ----

uint64_t real_time() { struct timespec time; clock_gettime(CLOCK_MONOTONIC, &time); return time.tv_sec * 1000ull + time.tv_nsec / 1000000; }
void real_fail(const char* why) { printf("FAILED: %s\n", why); fflush(stdout); _exit(1); }

void* real_memory(size_t size) {
    void* memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return memory == MAP_FAILED ? NULL : memory;
}

bool real_can_read(int file) { struct pollfd poll_file = { file, POLLIN, 0 }; return poll(&poll_file, 1, 0) > 0; }
bool real_event(void* event, size_t size) { return real_can_read(events[0]) && read(events[0], event, size) == (ssize_t) size; }
int real_accept(int server) { return accept(server, NULL, NULL); }
int real_close(int file) { return close(file); }
int64_t real_read(int file, void* data, size_t size) { int64_t length = read(file, data, size); return length < 0 ? 0 : length; }

int64_t real_write(int file, const void* data, size_t size) {
    int64_t length = send(file, data, size, MSG_DONTWAIT | MSG_NOSIGNAL);
    return length >= 0 ? length : errno == EAGAIN ? 0 : -1;
}

int real_wait(const int* files, int count, int64_t time) {
    struct pollfd list[count];

    for (int i = 0; i < count; i++) list[i] = (struct pollfd) { files[i] == -2 ? events[0] : files[i], POLLIN, 0 };
    if (poll(list, count, shared->is_late ? 0 : time > 1000 ? 1000 : (int) time) > 0) {
        for (int i = 0; i < count; i++) if (list[i].revents != 0) return i;
    }
    return shared->is_late ? count : 0;
}

// ---- A program ----

struct Program {
    int file;
    uint32_t base, root, visual;
    uint16_t number; // of the last request
    uint8_t* out;
    size_t out_size;
    uint8_t waiting[200][32]; // events and errors
    int num_waiting;
};

static void wait_to_read(struct Program* x) {
    struct pollfd list = { x->file, POLLIN, 0 };
    CHECK(poll(&list, 1, 15000) > 0); // or the server hangs
}

static bool take(struct Program* x, void* data, size_t size) {
    for (size_t done = 0; done < size;) {
        wait_to_read(x);
        ssize_t length = read(x->file, (uint8_t*) data + done, size - done);
        if (length <= 0) return false;
        done += length;
    }
    return true;
}

static struct Program* connect_program() {
    struct Program* x = calloc(1, sizeof(*x));
    struct sockaddr_un name = { .sun_family = AF_UNIX };
    socklen_t length = sizeof(name);
    uint8_t start[12] = { 'l', 0, 11 }, head[8], data[4000];

    CHECK(getsockname(shared->server, (struct sockaddr*) &name, &length) == 0);
    x->file = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(connect(x->file, (struct sockaddr*) &name, length) == 0);
    CHECK(write(x->file, start, 12) == 12 && take(x, head, 8) && head[0] == 1 && head[2] == 11);
    size_t size = *(uint16_t*) (head + 6) * 4;
    CHECK(size <= sizeof(data) && take(x, data, size));
    x->base = *(uint32_t*) (data + 4);
    const uint8_t* screen = data + 32 + (*(uint16_t*) (data + 16) + 3) / 4 * 4 + data[21] * 8;
    x->root = *(uint32_t*) screen;
    x->visual = *(uint32_t*) (screen + 32);
    CHECK(*(uint16_t*) (screen + 20) == 1024 && *(uint16_t*) (screen + 22) == 768 && screen[38] == 24);
    return x;
}

static void leave(struct Program* x) { close(x->file); free(x->out); free(x); }

static void add(struct Program* x, int code, int detail, const void* data, size_t size) {
    size_t total = 4 + (size + 3) / 4 * 4;
    uint8_t head[4] = { code, detail, total / 4, total / 4 >> 8 };

    x->out = realloc(x->out, x->out_size + total);
    memset(x->out + x->out_size, 0, total);
    memcpy(x->out + x->out_size, head, 4);
    if (size > 0) memcpy(x->out + x->out_size + 4, data, size);
    x->out_size += total;
    x->number++;
}
#define ASK(x, code, detail, ...) do { uint32_t words[] = { __VA_ARGS__ }; add(x, code, detail, words, sizeof(words)); } while (0)
#define TWO(a, b) ((uint32_t) (uint16_t) (a) | (uint32_t) (uint16_t) (b) << 16)

static void send_all(struct Program* x) {
    static uint8_t rest[65536];

    for (size_t done = 0; done < x->out_size;) {
        struct pollfd list = { x->file, POLLOUT | (x->num_waiting < 0 ? POLLIN : 0), 0 };
        CHECK(poll(&list, 1, 15000) > 0);
        if (list.revents & POLLIN && read(x->file, rest, sizeof(rest)) <= 0) break;
        if (list.revents & POLLOUT) {
            ssize_t length = send(x->file, x->out + done, x->out_size - done, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (length < 0 && errno != EAGAIN) break;
            done += length > 0 ? length : 0;
        }
    }
    x->out_size = 0;
}

// The answer to the last request. Others that come before it are kept.
static uint8_t* answer(struct Program* x) {
    static uint8_t data[1 << 20];

    send_all(x);
    while (true) {
        CHECK(take(x, data, 32));
        if (data[0] == 1) {
            size_t more = *(uint32_t*) (data + 4) * 4ull;
            CHECK(more <= sizeof(data) - 32 && take(x, data + 32, more) && *(uint16_t*) (data + 2) == x->number);
            return data;
        }
        CHECK(x->num_waiting < 200);
        memcpy(x->waiting[x->num_waiting++], data, 32);
    }
}

static void finish(struct Program* x) { add(x, 43, 0, NULL, 0); answer(x); } // all before this is done

static uint8_t* find_waiting(struct Program* x, int kind) {
    static uint8_t found[32];

    for (int tries = 0; tries < 200; tries++) {
        for (int i = 0; i < x->num_waiting; i++) {
            if ((x->waiting[i][0] & 0x7F) == kind) {
                memcpy(found, x->waiting[i], 32);
                memmove(x->waiting[i], x->waiting[i + 1], (--x->num_waiting - i) * 32);
                return found;
            }
        }
        usleep(tries == 0 ? 0 : 10000);
        finish(x);
    }
    return NULL;
}

static int find_error(struct Program* x) { finish(x); const uint8_t* error = find_waiting(x, 0); return error != NULL ? error[1] : 0; }

static uint32_t name_of(struct Program* x, const char* text) {
    uint8_t data[100];
    *(uint32_t*) data = strlen(text);
    memcpy(data + 4, text, strlen(text));
    add(x, 16, 0, data, 4 + strlen(text));
    return *(uint32_t*) (answer(x) + 8);
}

static void set_text(struct Program* x, uint32_t window, uint32_t property, const char* text) {
    uint32_t data[30] = { window, property, 31, 8, strlen(text) };
    memcpy(data + 5, text, strlen(text));
    add(x, 18, 0, data, 20 + strlen(text));
}

static uint32_t pixel(struct Program* x, uint32_t from, int left, int top) {
    ASK(x, 73, 2, from, TWO(left, top), TWO(1, 1), UINT32_MAX);
    return *(uint32_t*) (answer(x) + 32) & 0xFFFFFF;
}

// ---- What people do ----

static void happen(uint32_t window, uint32_t kind, int x, int y, uint32_t key, uint32_t held) {
    const struct SharedWindow* place = &shared->windows[window];
    uint32_t event[10] = { window, kind, x - place->x, y - place->y, x, y, key, held, 0, real_time() };

    if (kind == 10) { event[2] = x; event[3] = y; } // a new size
    CHECK(write(events[1], event, sizeof(event)) == sizeof(event));
}
enum { KEY_DOWN = 1, KEY_UP, BUTTON_DOWN, BUTTON_UP, MOVED, LEFT, OUTSIDE, HAS_KEYS, LOST_KEYS, RESIZED, MOVED_WINDOW, ASK_CLOSE, SCREEN_CHANGED };

static int find_open() {
    for (int i = 1; i < MOST_WINDOWS; i++) if (shared->windows[i].is_open) return i;
    return 0;
}

static int count_open() {
    int count = 0;
    for (int i = 1; i < MOST_WINDOWS; i++) count += shared->windows[i].is_open;
    return count;
}

static void wait_until_open(int count) {
    for (int tries = 0; count_open() != count; tries++) { CHECK(tries < 1000); usleep(5000); }
}

// ---- The tests ----

#define WANTED 0x2A807F // keys, buttons, moving, entering, showing, changes, the keyboard

static uint32_t make_window(struct Program* x, uint32_t number, int width, int height) {
    ASK(x, 1, 0, x->base + number, x->root, TWO(10, 20), TWO(width, height), TWO(0, 1), 0, 2 | 0x800, 0xFF0000, WANTED);
    return x->base + number;
}

static void test_windows() {
    struct Program* x = connect_program();
    uint32_t window = make_window(x, 1, 100, 60), tools = x->base + 2, picture = x->base + 3, inner = x->base + 4;

    set_text(x, window, 39, "A window");
    ASK(x, 55, 0, tools, window, 4, 0x00FF00); // draws in green
    CHECK(find_error(x) == 0 && count_open() == 0);
    ASK(x, 8, 0, window);
    CHECK(find_waiting(x, 19) != NULL && find_waiting(x, 12) != NULL && find_error(x) == 0);
    wait_until_open(1);
    int number = find_open();
    const struct SharedWindow* shown = &shared->windows[number];
    CHECK(strcmp(shown->title, "A window") == 0 && shown->width == 100 && shown->height == 60 && !shown->is_menu);
    CHECK(shown->pixels[0][0] == 0xFF0000 && shown->pixels[59][99] == 0xFF0000);
    set_text(x, window, 39, "Another name");
    finish(x);
    CHECK(strcmp(shown->title, "Another name") == 0);

    // drawing, here and in a picture that isn't shown
    ASK(x, 70, 0, window, tools, TWO(10, 10), TWO(20, 15));
    CHECK(pixel(x, window, 10, 10) == 0x00FF00 && pixel(x, window, 29, 24) == 0x00FF00);
    CHECK(pixel(x, window, 9, 10) == 0xFF0000 && pixel(x, window, 30, 24) == 0xFF0000 && pixel(x, window, 29, 25) == 0xFF0000);
    CHECK(shown->pixels[24][29] == 0x00FF00 && shown->pixels[25][29] == 0xFF0000);
    ASK(x, 53, 24, picture, window, TWO(50, 50));
    ASK(x, 62, 0, window, picture, tools, TWO(0, 0), TWO(0, 0), TWO(50, 50));
    CHECK(pixel(x, picture, 10, 10) == 0x00FF00 && pixel(x, picture, 40, 40) == 0xFF0000);
    ASK(x, 62, 0, picture, window, tools, TWO(10, 10), TWO(60, 30), TWO(20, 15));
    CHECK(pixel(x, window, 60, 30) == 0x00FF00 && pixel(x, window, 80, 44) == 0xFF0000);
    ASK(x, 65, 0, window, tools, TWO(0, 50), TWO(99, 50)); // a line
    CHECK(pixel(x, window, 0, 50) == 0x00FF00 && pixel(x, window, 50, 50) == 0x00FF00 && pixel(x, window, 50, 51) == 0xFF0000);
    ASK(x, 61, 0, window, TWO(0, 0), TWO(0, 0)); // clear everything
    CHECK(pixel(x, window, 10, 10) == 0xFF0000 && pixel(x, window, 50, 50) == 0xFF0000);

    // a window in it, which isn't one for Folf-OS
    ASK(x, 1, 0, inner, window, TWO(50, 10), TWO(30, 20), TWO(0, 1), 0, 2, 0x0000FF);
    ASK(x, 8, 0, inner);
    CHECK(pixel(x, inner, 0, 0) == 0x0000FF && count_open() == 1 && shown->pixels[10][50] == 0x0000FF && shown->pixels[10][49] == 0xFF0000);
    ASK(x, 70, 0, window, tools, TWO(0, 0), TWO(100, 60)); // this stays behind it
    CHECK(pixel(x, inner, 5, 5) == 0x0000FF && pixel(x, window, 49, 10) == 0x00FF00);
    ASK(x, 10, 0, inner);
    finish(x);
    CHECK(shown->pixels[10][50] == 0xFF0000);

    // people make it bigger
    happen(number, RESIZED, 150, 90, 0, 0);
    uint8_t* event = find_waiting(x, 22);
    CHECK(event != NULL);
    while (*(uint16_t*) (event + 20) != 150) CHECK((event = find_waiting(x, 22)) != NULL);
    ASK(x, 14, 0, window);
    event = answer(x);
    CHECK(*(uint16_t*) (event + 16) == 150 && *(uint16_t*) (event + 18) == 90);

    // the screen gets another size
    ASK(x, 2, 0, x->root, 0x800, 0x20000);
    finish(x);
    shared->width = 800;
    shared->height = 600;
    happen(0, SCREEN_CHANGED, 0, 0, 0, 0);
    usleep(50000);
    ASK(x, 14, 0, x->root);
    event = answer(x);
    CHECK(*(uint16_t*) (event + 16) == 800 && *(uint16_t*) (event + 18) == 600);
    CHECK((event = find_waiting(x, 22)) != NULL && *(uint32_t*) (event + 8) == x->root && *(uint16_t*) (event + 20) == 800);
    shared->width = shared->height = 0;
    happen(0, SCREEN_CHANGED, 0, 0, 0, 0);
    finish(x);
    CHECK(shown->is_open && count_open() == 1);
    ASK(x, 10, 0, window);
    finish(x);
    wait_until_open(0);
    leave(x);
}

static void test_input() {
    struct Program* x = connect_program();
    uint32_t window = make_window(x, 1, 100, 60);

    ASK(x, 8, 0, window);
    finish(x);
    wait_until_open(1);
    int number = find_open();
    const struct SharedWindow* shown = &shared->windows[number];
    happen(number, HAS_KEYS, 0, 0, 0, 0);
    CHECK(find_waiting(x, 9) != NULL);
    happen(number, KEY_DOWN, 0, 0, 30, 0); // A
    happen(number, KEY_UP, 0, 0, 30, 0);
    uint8_t* event = find_waiting(x, 2);
    CHECK(event != NULL && event[1] == 38 && *(uint32_t*) (event + 12) == window);
    CHECK((event = find_waiting(x, 3)) != NULL && event[1] == 38);
    ASK(x, 101, 0, 38 | 1 << 8); // what is on it
    event = answer(x);
    CHECK(event[1] >= 2 && *(uint32_t*) (event + 32) == 'a' && *(uint32_t*) (event + 36) == 'A');

    happen(number, MOVED, shown->x + 7, shown->y + 9, 0, 0);
    happen(number, BUTTON_DOWN, shown->x + 7, shown->y + 9, 3, 1);
    happen(number, BUTTON_UP, shown->x + 7, shown->y + 9, 3, 1);
    CHECK(find_waiting(x, 7) != NULL && (event = find_waiting(x, 4)) != NULL);
    CHECK(event[1] == 3 && *(int16_t*) (event + 24) == 7 && *(int16_t*) (event + 26) == 9 && *(uint16_t*) (event + 28) == 1);
    CHECK((event = find_waiting(x, 5)) != NULL && *(uint16_t*) (event + 28) == (1 | 0x400));
    happen(number, LEFT, 0, 0, 0, 0);
    CHECK(find_waiting(x, 8) != NULL);

    // where the mouse is while it isn't in one of its windows
    shared->mouse_x = 900;
    shared->mouse_y = 700;
    for (int i = 0; i < 2; i++) { ASK(x, 38, 0, window); event = answer(x); }
    CHECK(*(int16_t*) (event + 16) == 900 && *(int16_t*) (event + 18) == 700 && *(int16_t*) (event + 20) == 900 - shown->x);

    // the button in the frame: the program is asked if it wants that, or else it ends
    uint32_t protocols = name_of(x, "WM_PROTOCOLS"), wanted = name_of(x, "WM_DELETE_WINDOW");
    ASK(x, 18, 0, window, protocols, 4, 32, 1, wanted);
    finish(x);
    happen(number, ASK_CLOSE, 0, 0, 0, 0);
    event = find_waiting(x, 33);
    CHECK(event != NULL && *(uint32_t*) (event + 8) == protocols && *(uint32_t*) (event + 12) == wanted && count_open() == 1);
    ASK(x, 19, 0, window, protocols);
    finish(x);
    happen(number, ASK_CLOSE, 0, 0, 0, 0);
    uint8_t byte;
    while (take(x, &byte, 1)) {}
    wait_until_open(0);
    leave(x);
}

static void test_problems() {
    struct Program* x = connect_program();
    struct Program* other = connect_program();
    uint32_t window = make_window(x, 1, 50, 50);

    ASK(x, 8, 0, 0x12345678);
    CHECK(find_error(x) == 3); // no such window
    ASK(x, 126, 0, 0);
    CHECK(find_error(x) == 1); // no such request
    ASK(x, 1, 0, window, x->root);
    CHECK(find_error(x) == 16); // too short
    ASK(x, 1, 0, window, x->root, TWO(0, 0), TWO(9, 9), TWO(0, 1), 0, 0);
    CHECK(find_error(x) == 14); // that number is used
    ASK(x, 1, 0, x->base + 9, x->root, TWO(0, 0), TWO(0, 9), TWO(0, 1), 0, 0);
    CHECK(find_error(x) == 2); // no width
    ASK(x, 1, 0, other->base + 9, x->root, TWO(0, 0), TWO(9, 9), TWO(0, 1), 0, 0);
    CHECK(find_error(x) == 14); // the number of another program
    ASK(x, 53, 24, x->base + 9, window, TWO(65535, 65535));
    CHECK(find_error(x) == 11); // too much memory

    // what a program had is gone when it ends, also when it stops in the middle of a request
    ASK(x, 8, 0, window);
    finish(x);
    wait_until_open(1);
    CHECK(write(x->file, "\1\0\40", 3) == 3);
    leave(x);
    wait_until_open(0);
    ASK(other, 14, 0, window);
    CHECK(find_error(other) == 9);
    leave(other);
}

// Requests without any sense. The server may say no, but must go on.
static uint32_t random_number(const struct Program* x) {
    switch (rand() % 8) {
        case 0: return rand() ^ (uint32_t) rand() << 16;
        case 1: return (uint32_t[]) { 0xFFFF, 0x7FFF, 0x8000, 0x10000, UINT32_MAX, 0x80000000 }[rand() % 6];
        case 2: case 3: return rand() % 70;
        case 4: return TWO(rand() % 400, rand() % 400);
        default: return rand() % 9 == 0 ? x->root : x->base + 1 + rand() % 12;
    }
}

static void test_random(int seed) {
    struct Program* x = connect_program();

    srand(seed);
    for (int i = 1; i < 5; i++) make_window(x, i, 1 + rand() % 300, 1 + rand() % 300);
    for (int i = 5; i < 8; i++) ASK(x, 53, i == 5 ? 1 : 24, x->base + i, x->root, TWO(1 + rand() % 200, 1 + rand() % 200));
    for (int i = 8; i < 11; i++) ASK(x, 55, 0, x->base + i, x->base + (i == 8 ? 5 : 1), 0);
    ASK(x, 8, 0, x->base + 1);
    x->num_waiting = -1; // not interested in answers
    for (int i = 0; i < 1500; i++) {
        uint32_t data[14];
        int code = rand() % 3 == 0 ? 61 + rand() % 18 : rand() % 5 == 0 ? 130 : rand() % 128;
        for (int j = 0; j < 14; j++) data[j] = random_number(x);
        if (code >= 61 && code < 79) { data[0] = x->base + 1 + rand() % 7; data[1] = x->base + 8 + rand() % 3; }
        if (code == 113 || code == 36) continue; // ends programs, or makes the others wait
        add(x, code, rand() % 3 == 0 ? rand() : rand() % 40, data, rand() % 14 * 4);
    }
    send_all(x);
    leave(x);
    x = connect_program(); // is it still there?
    finish(x);
    leave(x);
    wait_until_open(0);
}

int main(int argc, char** argv) {
    struct sockaddr_un name = { .sun_family = AF_UNIX }; // the system finds one
    int first = argc == 3 ? atoi(argv[1]) : 1, count = argc == 3 ? atoi(argv[2]) : 15, state;

    shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    shared->server = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(pipe(events) == 0 && bind(shared->server, (struct sockaddr*) &name, sizeof(name.sun_family)) == 0 && listen(shared->server, 20) == 0);
    server_process = fork();
    if (server_process == 0) exit(server_main());

    struct Program* first_program = connect_program(); // so the server stays
    test_windows();
    test_input();
    test_problems();
    for (int i = 0; i < count; i++) test_random(first + i);
    test_windows();

    // it ends when nobody needs it
    shared->is_late = true;
    leave(first_program);
    CHECK(waitpid(server_process, &state, 0) == server_process && WIFEXITED(state) && WEXITSTATUS(state) == 0);
    printf("x11: all tests passed\n");
    return 0;
}
