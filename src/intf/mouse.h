#pragma once

#include <stdbool.h>
#include <stdint.h>

// A PS/2 mouse, or a USB one. Some BIOSes make that look like the old kind.

// Switch the mouse on or off. False if there is none, but one with USB can come later.
bool mouse_start();
void mouse_stop();

// keyboard.c calls this for each byte that came from the mouse. They share a
// controller.
// Is someone waiting for answers of the mouse? Then the interrupt handler must
// leave them alone. It may run on another processor.
bool mouse_is_answering();

void mouse_handle_byte(uint8_t byte);

// For usb_input.c: how many other mice there are, and what one did. Down is positive.
#define MOUSE_PS2 0
#define MOUSE_USB 1
#define MOUSE_BUTTON_LEFT (1 << 0)
#define MOUSE_BUTTON_RIGHT (1 << 1)
#define MOUSE_BUTTON_MIDDLE (1 << 2)
void mouse_count_others(int change);
void mouse_move(int kind, int x, int y, uint8_t buttons);
void mouse_turn(int steps); // the wheel. Down is positive here too.

struct MouseChange {
    int x; // how far it moved since the last call
    int y; // down is positive
    bool was_clicked; // the left button went down since the last call
    bool was_right_clicked;
    bool is_down;
    uint8_t clicked; // all buttons that went down, as above
    uint8_t buttons; // that are down now
    int wheel; // steps down since the last call, or up if it is negative
};

// What someone likes. Until this is called, and after mouse_start, it is the normal way.
#define MOUSE_NORMAL_SPEED 3 // from 1 to 5
void mouse_set_options(int speed, bool is_wheel_reversed, bool is_left_handed);

// False if nothing happened.
bool mouse_take_change(struct MouseChange* change);
