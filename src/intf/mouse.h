#pragma once

#include <stdbool.h>
#include <stdint.h>

// A PS/2 mouse, or a USB one that the BIOS makes look like that.

// Switch the mouse on or off. False if there is none.
bool mouse_start();
void mouse_stop();

// keyboard.c calls this for each byte that came from the mouse. They share a
// controller.
// Is someone waiting for answers of the mouse? Then the interrupt handler must
// leave them alone. It may run on another processor.
bool mouse_is_answering();

void mouse_handle_byte(uint8_t byte);

struct MouseChange {
    int x; // how far it moved since the last call
    int y; // down is positive
    bool was_clicked; // the left button went down since the last call
    bool was_right_clicked;
    bool is_down;
};

// False if nothing happened.
bool mouse_take_change(struct MouseChange* change);
