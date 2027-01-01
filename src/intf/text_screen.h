#pragma once

#include "graphics.h"

#include <stdbool.h>

// The text screen on computers with UEFI. Their video cards have no text mode, so this
// draws the letters of the first console as pixels. It looks for changes all the time,
// just like a real text mode.

#define TEXT_SCREEN_MIN_WIDTH 640
#define TEXT_SCREEN_MIN_HEIGHT 400

extern const uint32_t text_colors[16]; // 0xRRGGBB, in the order of print.h

void text_screen_start(const struct Graphics* graphics);
bool text_screen_exists();

// The desktop hides it, and shows it again at the end.
void text_screen_show(bool is_shown);

// Draw a small part of what changed. The clock calls this every millisecond.
void text_screen_tick();

// Draw everything now: for when there are no interrupts.
void text_screen_update();
