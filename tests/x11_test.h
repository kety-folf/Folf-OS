#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What x11_test.c and the server in x11_test_computer.c both use. They are two processes.

#define MOST_WINDOWS 64
#define MOST_SIZE 400

struct SharedWindow {
    volatile bool is_open;
    bool is_menu;
    int x, y, width, height;
    char title[64];
    uint32_t pixels[MOST_SIZE][MOST_SIZE];
};

struct Shared {
    struct SharedWindow windows[MOST_WINDOWS];
    int mouse_x, mouse_y;
    int width, height; // of the screen, if it isn't the normal size
    int server; // where programs connect to
    volatile bool is_late; // waiting always takes too long
};
extern struct Shared* shared;

int server_main();
uint64_t real_time();
void* real_memory(size_t size);
bool real_event(void* event, size_t size);
int real_accept(int server);
int real_close(int file);
int64_t real_read(int file, void* data, size_t size);
int64_t real_write(int file, const void* data, size_t size);
bool real_can_read(int file);
int real_wait(const int* files, int count, int64_t time);
void real_fail(const char* why);
