// Tests for the events of windows with pixels. Runs on the build machine: make test
#include "desktop.h"
#include "open_files.h"
#include "pixel_windows.h"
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
#define ADDRESS(data) ((uint64_t) (data))

static struct Task program, other, thread;
static struct Task* current = &program;
static bool has_desktop = true;
static int opened, shown, closed;
static struct PixelWindow last;

struct Task* tasks_current() { return current; }
bool user_memory_check(uint64_t address, uint64_t size, bool can_write) { (void) can_write; return address > 4096 && size < 1ull << 40; }
void* memory_alloc(size_t size) { return malloc(size); }
void memory_free(void* data) { free(data); }
bool desktop_is_running() { return has_desktop; }
int desktop_open_pixels(struct Task* owner, struct PixelWindow* wanted) { CHECK(owner == tasks_program(current)); last = *wanted; wanted->x = 33; return ++opened; }
bool desktop_change_pixels(const struct Task* owner, uint64_t number, struct PixelWindow* wanted, uint32_t what) { (void) owner; (void) what; last = *wanted; return number == 1; }
bool desktop_show_pixels(const struct Task* owner, uint64_t number, const struct PixelPart* part) { (void) owner; (void) part; shown++; return number == 1; }
bool desktop_close_pixels(const struct Task* owner, uint64_t number) { (void) owner; closed++; return number == 1; }
void desktop_close_all_pixels(const struct Task* owner) { (void) owner; closed = 100; }
void desktop_read_pointer(struct PixelEvent* event) { *event = (struct PixelEvent) { .screen_x = 5, .screen_y = 6 }; }

static void add(uint32_t window, uint32_t kind, int x) {
    struct PixelEvent event = { .window = window, .kind = kind, .x = x };
    pixel_events_add(&program, &event);
}

static struct PixelEvent event;
static bool next() { return pixel_call_next_event(ADDRESS(&event)) == 1; }
static bool is_next(uint32_t window, uint32_t kind, int x) { return next() && event.window == window && event.kind == kind && event.x == x; }

static void test_calls() {
    struct PixelWindow window = { .width = 10, .height = 20, .title = "x" };
    uint32_t pixels[4] = { 0 };
    struct PixelPart part = { 0, 0, 2, 2, 2, pixels };

    CHECK(pixel_call_next_event(ADDRESS(&event)) == 0 && event.screen_x == 0); // not for programs without windows
    CHECK(!pixel_events_waiting() && pixel_call_next_event(0) < 0);
    add(1, PIXELS_MOVED, 1); // nobody wants that
    CHECK(pixel_call_open(0) < 0);
    has_desktop = false;
    CHECK(pixel_call_open(ADDRESS(&window)) < 0);
    has_desktop = true;
    window.width = 0;
    CHECK(pixel_call_open(ADDRESS(&window)) < 0);
    window.width = 10;
    CHECK(opened == 0 && pixel_call_open(ADDRESS(&window)) == 1 && window.x == 33 && last.width == 10);
    CHECK(pixel_call_next_event(ADDRESS(&event)) == 0 && event.kind == PIXELS_NOTHING && event.screen_x == 5 && event.screen_y == 6);

    CHECK(pixel_call_change(1, ADDRESS(&window), PIXELS_TITLE) == 0 && pixel_call_change(2, ADDRESS(&window), PIXELS_TITLE) < 0);
    CHECK(pixel_call_change(1, 0, PIXELS_TITLE) < 0);
    window.height = -1;
    CHECK(pixel_call_change(1, ADDRESS(&window), PIXELS_SIZE) < 0 && pixel_call_change(1, ADDRESS(&window), PIXELS_PLACE) == 0);

    CHECK(pixel_call_show(1, ADDRESS(&part)) == 0 && shown == 1 && pixel_call_show(2, ADDRESS(&part)) < 0 && pixel_call_show(1, 0) < 0);
    shown = 0;
    struct PixelPart wrong = part;
    wrong.pixels = NULL;
    CHECK(pixel_call_show(1, ADDRESS(&wrong)) < 0);
    wrong = part;
    wrong.stride = 1ull << 62; // so the size of it all doesn't fit in 64 bits
    CHECK(pixel_call_show(1, ADDRESS(&wrong)) < 0);
    wrong = part;
    wrong.height = -5;
    CHECK(pixel_call_show(1, ADDRESS(&wrong)) < 0 && shown == 0);
    CHECK(pixel_call_change(1, 0, 0) == 0 && closed == 1);
}

static void test_events() {
    // only the last place counts, but not if something was done in between
    add(1, PIXELS_MOVED, 1);
    add(1, PIXELS_MOVED, 2);
    add(1, PIXELS_BUTTON_DOWN, 2);
    add(1, PIXELS_MOVED, 3);
    add(2, PIXELS_MOVED, 4);
    add(1, PIXELS_RESIZED, 10);
    add(2, PIXELS_RESIZED, 11);
    add(1, PIXELS_RESIZED, 12);
    CHECK(pixel_events_waiting() && pixel_events_has(&program, 1, PIXELS_RESIZED) && !pixel_events_has(&program, 1, PIXELS_KEY_UP));
    current = &other;
    CHECK(!pixel_events_waiting() && !next());
    current = &thread; // threads of the same program have the same ones
    CHECK(pixel_events_waiting() && is_next(1, PIXELS_MOVED, 2));
    current = &program;
    CHECK(is_next(1, PIXELS_BUTTON_DOWN, 2) && is_next(1, PIXELS_MOVED, 3) && is_next(2, PIXELS_MOVED, 4));
    CHECK(is_next(1, PIXELS_RESIZED, 12) && is_next(2, PIXELS_RESIZED, 11) && !next());

    // after closing, only that something isn't held any more
    add(1, PIXELS_KEY_DOWN, 1);
    add(1, PIXELS_KEY_UP, 2);
    add(2, PIXELS_KEY_DOWN, 3);
    add(1, PIXELS_BUTTON_UP, 4);
    pixel_events_forget(&program, 1);
    pixel_events_forget(&other, 1);
    CHECK(is_next(0, PIXELS_KEY_UP, 2) && is_next(2, PIXELS_KEY_DOWN, 3) && is_next(0, PIXELS_BUTTON_UP, 4) && !next());

    // when a program doesn't look, keys fit longer than where the mouse is
    for (int i = 0; i < 500; i++) add(1 + i % 2, PIXELS_MOVED, i);
    int num_moved = 0, num_keys = 0;
    for (int i = 0; i < 500; i++) add(1, PIXELS_KEY_DOWN, i);
    while (next()) *(event.kind == PIXELS_MOVED ? &num_moved : &num_keys) += 1;
    CHECK(num_moved == 192 && num_keys == 64);

    current = &other;
    pixel_windows_end();
    current = &program;
    add(1, PIXELS_KEY_DOWN, 1);
    CHECK(pixel_events_waiting());
    pixel_windows_end();
    CHECK(closed == 100 && !pixel_events_waiting());
}

int main() {
    thread.program = &program;
    test_calls();
    test_events();
    printf("windows with pixels: all tests passed\n");
    return 0;
}
