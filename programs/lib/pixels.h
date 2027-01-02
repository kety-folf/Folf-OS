#pragma once

#include "folf.h"

// For programs that open their own windows, as many as they like, and draw every pixel. They
// hear exactly where the mouse is, and when each key goes down and up. This needs Folf-OS
// 3.5 or newer. paint.h is easier for programs with one window.
//
// Folf-OS keeps what was shown, so nothing has to be drawn again when a window was covered.
// It draws the frame too. All sizes are in pixels and without the frame, and all colors are
// 0xRRGGBB.

#define PIXELS_ANYWHERE INT32_MIN // as x: Folf-OS finds a place

// Flags
#define PIXELS_MENU 1 // no frame, on top of everything else, and it doesn't get the keys

enum PixelsPointer {
    PIXELS_ARROW,
    PIXELS_LEFT_RIGHT,
    PIXELS_UP_DOWN,
    PIXELS_FALLING, // from left top to right bottom
    PIXELS_RISING,
    PIXELS_TEXT = 6,
};

struct PixelWindow {
    int32_t x; // on the screen
    int32_t y;
    int32_t width;
    int32_t height;
    int32_t least_width; // what people can make of it. 0 is no limit.
    int32_t least_height;
    int32_t most_width;
    int32_t most_height;
    int32_t base_width; // only this and some whole steps
    int32_t base_height;
    int32_t step_width;
    int32_t step_height;
    uint32_t flags;
    uint32_t pointer;
    char title[64];
};

// Open a window. Its place and size may become different from what was asked for. Returns its
// number, or a problem. A window is closed when the program ends.
int pixels_open(struct PixelWindow* window);
int pixels_close(int number);

// What to change, to add together
#define PIXELS_PLACE 1
#define PIXELS_SIZE 2
#define PIXELS_LIMITS 4
#define PIXELS_TITLE 8
#define PIXELS_POINTER 16
#define PIXELS_RAISE 32 // and give it the keys
int pixels_change(int number, struct PixelWindow* window, uint32_t what);

// Show new pixels in a part of a window.
struct PixelPart {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    uint64_t stride; // pixels from one row to the next
    const uint32_t* pixels;
};
int pixels_show(int number, const struct PixelPart* part);

enum PixelEventKind {
    PIXELS_NOTHING,
    PIXELS_KEY_DOWN, // also again and again while it is held
    PIXELS_KEY_UP,
    PIXELS_BUTTON_DOWN, // 1 is left, 2 the middle, 3 right, and 4 and 5 are the wheel
    PIXELS_BUTTON_UP,
    PIXELS_MOVED, // the mouse. While a button is down, also outside the window.
    PIXELS_LEFT, // the mouse is somewhere else now
    PIXELS_CLICK_OUTSIDE, // on something that isn't from this program
    PIXELS_HAS_KEYS, // what is typed goes to this window now
    PIXELS_LOST_KEYS,
    PIXELS_RESIZED, // x and y are the new size
    PIXELS_MOVED_WINDOW, // x and y are the new place
    PIXELS_ASK_CLOSE, // someone wants to close it
    PIXELS_SCREEN_CHANGED, // it has another size now (see computer.h)
};

// Add these together
#define PIXELS_SHIFT 1
#define PIXELS_CAPS_LOCK 2
#define PIXELS_CONTROL 4
#define PIXELS_ALT 8

#define PIXELS_EXTENDED_KEY 0x100 // one that PS/2 keyboards send after 0xE0

struct PixelEvent {
    uint32_t window; // or 0, also for a button or key that is released after its window closed
    uint32_t kind;
    int32_t x; // of the mouse in the window
    int32_t y;
    int32_t screen_x;
    int32_t screen_y;
    uint32_t key; // the number that PS/2 keyboards send, or the button
    uint32_t held; // keys from the list above
    uint32_t buttons; // that are down: 1 is left, 2 the middle, 4 right
    uint32_t time; // ms since the computer started
};

// Get the next thing that happened, if there is any. This never waits. To wait, give
// wait_for_any() this instead of a file. If nothing happened, the event is PIXELS_NOTHING and
// says where the mouse is, also outside the program's windows.
#define MY_WINDOWS -2
bool pixels_next_event(struct PixelEvent* event);

// Write as much as fits without waiting. 0 if that is nothing.
int64_t file_write_now(int file, const void* data, size_t size);
