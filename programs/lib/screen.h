#pragma once

#include "folf.h"

// The size of the whole screen, for the settings app. For Folf-OS 1.7 or newer. The size
// of your own window is in app.h.

#define SCREEN_MOST_SIZES 32

#define SCREEN_NOT_ALLOWED -11 // only admins can change it

struct ScreenSize {
    uint16_t width;
    uint16_t height;
};

int screen_get_sizes(struct ScreenSize sizes[SCREEN_MOST_SIZES]); // how many, or a problem below 0

// Use another size. Call screen_keep soon, or the old one comes back by itself, in
// case nothing can be seen. Below 0 is a problem. 1 means that nothing changed, because
// this computer has to restart for it: then screen_keep says what to use from then on.
int64_t screen_try(struct ScreenSize size);
int64_t screen_keep(struct ScreenSize size);
void screen_go_back();
