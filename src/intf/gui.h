#pragma once

#include "mouse.h"

#include <stdbool.h>
#include <stdint.h>

// What the desktop and the login screen share: the screen in graphics mode, the mouse,
// and drawing boxes. One can leave the screen open for the other.

#define COLOR_FACE 0xC0C0C0
#define COLOR_LIGHT 0xFFFFFF
#define COLOR_SHADOW 0x707070
#define COLOR_EDGE 0x000000
#define COLOR_TITLE 0x8A3B12
#define COLOR_OTHER_TITLE 0x808080
#define COLOR_TITLE_TEXT 0xFFFFFF

// A part of the screen
struct Area {
    int x;
    int y;
    int width;
    int height;
};

static inline int limit(int value, int start, int end) {
    return value < start ? start : value > end ? end : value;
}

static inline bool is_inside(const struct Area* area, int x, int y) {
    return x >= area->x && x < area->x + area->width && y >= area->y && y < area->y + area->height;
}

// Switch from the text screen to graphics, and start the mouse. Does nothing if that
// is done already. Returns what is wrong, or NULL.
const char* gui_open();
void gui_close(); // back to the text screen
bool gui_is_open();

// Use another size, or keep the old one. Everything must be drawn again.
void gui_change_size(uint32_t size); // width | height << 16
uint32_t gui_size();

extern int mouse_x;
extern int mouse_y;
bool gui_has_mouse();

// Move mouse_x and mouse_y. False if the mouse did nothing. To show the change, call
// canvas_move_pointer.
bool gui_take_mouse(struct MouseChange* change);

// A box that seems to stand out, or to be pressed in.
void gui_draw_box(struct Area area, bool is_pressed);

// The version, on top of the background.
struct Area gui_version_area();
void gui_draw_version();

// The date and time, on the right side of a bar.
#define CLOCK_WIDTH 192
void gui_draw_clock(struct Area bar);
bool gui_update_clock(); // true if it must be drawn again

// Draw as much of a text as fits in an area.
void gui_draw_label(struct Area area, int margin, const char* text, uint32_t color, uint32_t background);
