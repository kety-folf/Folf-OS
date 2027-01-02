#pragma once

#include <stdbool.h>
#include <stdint.h>

// Programs can open windows of their own and draw every pixel (see programs/lib/pixels.h,
// which has the same structures). desktop.c draws the frames and has the pixels, and this
// keeps what happened to the windows until their program asks for it.

struct Task;

#define PIXELS_ANYWHERE INT32_MIN // as x
#define PIXELS_MOST 4096 // the biggest width and height
#define PIXELS_MENU 1 // a flag: no frame, and on top of everything else
#define PIXELS_TEXT_POINTER 6

struct PixelWindow {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    int32_t least_width;
    int32_t least_height;
    int32_t most_width;
    int32_t most_height;
    int32_t base_width;
    int32_t base_height;
    int32_t step_width;
    int32_t step_height;
    uint32_t flags;
    uint32_t pointer;
    char title[64];
};

// What to change
#define PIXELS_PLACE 1
#define PIXELS_SIZE 2
#define PIXELS_LIMITS 4
#define PIXELS_TITLE 8
#define PIXELS_POINTER 16
#define PIXELS_RAISE 32

struct PixelPart {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    uint64_t stride;
    const uint32_t* pixels; // in the program's memory
};

enum PixelEventKind {
    PIXELS_NOTHING,
    PIXELS_KEY_DOWN,
    PIXELS_KEY_UP,
    PIXELS_BUTTON_DOWN,
    PIXELS_BUTTON_UP,
    PIXELS_MOVED,
    PIXELS_LEFT,
    PIXELS_CLICK_OUTSIDE,
    PIXELS_HAS_KEYS,
    PIXELS_LOST_KEYS,
    PIXELS_RESIZED,
    PIXELS_MOVED_WINDOW,
    PIXELS_ASK_CLOSE,
    PIXELS_SCREEN_CHANGED,
};

struct PixelEvent {
    uint32_t window;
    uint32_t kind;
    int32_t x;
    int32_t y;
    int32_t screen_x;
    int32_t screen_y;
    uint32_t key;
    uint32_t held;
    uint32_t buttons;
    uint32_t time;
};

// For desktop.c. The owner is the first thread of a program.
void pixel_events_add(const struct Task* owner, const struct PixelEvent* event);
void pixel_events_forget(const struct Task* owner, uint32_t window); // those of one window
bool pixel_events_has(const struct Task* owner, uint32_t window, uint32_t kind);

// For wait_for_any(): did something happen to the windows of the current program?
bool pixel_events_waiting();

// The system calls
int64_t pixel_call_open(uint64_t address);
int64_t pixel_call_change(uint64_t number, uint64_t address, uint64_t what);
int64_t pixel_call_show(uint64_t number, uint64_t address);
int64_t pixel_call_next_event(uint64_t address);

// Call when a program ends.
void pixel_windows_end();
