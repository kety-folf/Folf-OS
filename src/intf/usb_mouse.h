#pragma once

#include <stdbool.h>
#include <stdint.h>

// What the messages of a USB mouse mean. Each mouse describes that in its own way: the simple
// messages for a BIOS have no wheel.

struct MouseField { // a number in a message
    uint16_t bit; // where it starts
    uint8_t size; // in bits, or 0 if there is none
};

struct MouseReport {
    uint8_t number; // what the message starts with, or 0 if it has no number
    uint32_t size; // bytes, with the number
    struct MouseField x;
    struct MouseField y;
    struct MouseField wheel;
    struct MouseField left;
    struct MouseField right;
};

struct MouseMessage {
    int x;
    int y; // down is positive
    int wheel; // here too
    uint8_t buttons; // as in mouse.h
};

// Read the description. False if it isn't about a normal mouse.
bool usb_mouse_understand(const uint8_t* data, uint32_t size, struct MouseReport* report);

// False if this message is about something else.
bool usb_mouse_read(const struct MouseReport* report, const uint8_t* data, uint32_t size, struct MouseMessage* message);
