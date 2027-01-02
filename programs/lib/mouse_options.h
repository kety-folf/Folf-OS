#pragma once

#include "folf.h"

// How the mouse works for the person who uses this, as settings.txt remembers it. This
// needs Folf-OS 2.9 or newer.

#define MOUSE_SPEEDS 5

struct MouseOptions {
    int speed; // from 1 to MOUSE_SPEEDS
    bool is_wheel_reversed;
    bool is_left_handed; // the right button clicks
};

void mouse_load(struct MouseOptions* options); // the normal ones if there is no file
bool mouse_save(const struct MouseOptions* options);
bool mouse_use(const struct MouseOptions* options); // until the desktop ends
