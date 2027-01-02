// The X11 server with a pretend Folf-OS around it, for x11_test.c. That has the real files of
// this computer, because both have functions with the same names.
#define main server_main
#include "../programs/built_in/x11.c"
#undef main

#include "connect.h"
#include "pixels.h"
#include "x11_test.h"

static struct PixelWindow windows[MOST_WINDOWS];
struct Shared* shared;

uint64_t time_ms() { return real_time(); }
void print(const char* text) { (void) text; }
void* memory_grow(size_t size) { return real_memory(size); }

bool computer_details(struct ComputerDetails* details) {
    details->screen_width = shared->width > 0 ? shared->width : 1024;
    details->screen_height = shared->height > 0 ? shared->height : 768;
    return true;
}

static int tell(int number, const struct PixelWindow* window) {
    struct SharedWindow* to = &shared->windows[number];

    to->is_open = window != NULL;
    if (window != NULL) {
        to->x = window->x;
        to->y = window->y;
        to->width = window->width;
        to->height = window->height;
        to->is_menu = window->flags & PIXELS_MENU;
        memcpy(to->title, window->title, sizeof(to->title));
    }
    return 0;
}

int pixels_open(struct PixelWindow* window) {
    for (int i = 1; i < MOST_WINDOWS; i++) {
        if (!shared->windows[i].is_open) {
            if (window->x == PIXELS_ANYWHERE) {
                window->x = 50;
                window->y = 40;
            }
            window->width = window->width > MOST_SIZE ? MOST_SIZE : window->width;
            window->height = window->height > MOST_SIZE ? MOST_SIZE : window->height;
            windows[i] = *window;
            tell(i, window);
            return i;
        }
    }
    return -1;
}

int pixels_close(int number) { return tell(number, NULL); }

int pixels_change(int number, struct PixelWindow* window, uint32_t what) {
    struct PixelWindow* own = &windows[number];

    if (what & PIXELS_PLACE) { own->x = window->x; own->y = window->y; }
    if (what & PIXELS_SIZE) {
        own->width = window->width > MOST_SIZE ? MOST_SIZE : window->width;
        own->height = window->height > MOST_SIZE ? MOST_SIZE : window->height;
    }
    if (what & PIXELS_TITLE) memcpy(own->title, window->title, sizeof(own->title));
    *window = *own;
    return tell(number, own);
}

int pixels_show(int number, const struct PixelPart* part) {
    if (part->x < 0 || part->y < 0 || part->width <= 0 || part->height <= 0 || !shared->windows[number].is_open) {
        real_fail("a wrong part was shown");
    }
    for (int y = 0; y < part->height && part->y + y < MOST_SIZE; y++) {
        for (int x = 0; x < part->width && part->x + x < MOST_SIZE; x++) {
            shared->windows[number].pixels[part->y + y][part->x + x] = part->pixels[y * part->stride + x];
        }
    }
    return 0;
}

bool pixels_next_event(struct PixelEvent* event) {
    if (real_event(event, sizeof(*event))) {
        return true;
    }
    memset(event, 0, sizeof(*event));
    event->screen_x = shared->mouse_x;
    event->screen_y = shared->mouse_y;
    return false;
}

int server_open_program(const char* name) { (void) name; return shared->server; }
int server_accept(int server) { return real_accept(server); }
int file_close(int file) { return real_close(file); }
int64_t file_read(int file, void* data, size_t size) { return real_read(file, data, size); }
int64_t file_write_now(int file, const void* data, size_t size) { return real_write(file, data, size); }
bool file_can_read(int file) { return real_can_read(file); }
int wait_for_any(const int* files, int count, int64_t time) { return real_wait(files, count, time); }
