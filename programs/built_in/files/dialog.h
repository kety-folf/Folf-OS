#pragma once

#include "inspect.h"
#include "work.h"

// Small boxes on top of the window. Each waits until it is answered, and the window has to be
// drawn again afterwards.

// Draws the whole window without showing it. The boxes need that when it gets another size.
typedef void (*DrawWindow)();
void dialog_start(DrawWindow draw_window);

void dialog_tell(const char* title, const char* text);
void dialog_details(const char* title, const struct Details* details);
bool dialog_confirm(const char* title, const char* text, const char* yes);

// Change a text. False if it is empty then, or if they don't want to.
bool dialog_ask(const char* title, char* text, size_t size);

struct Choice {
    const char* text;
    const char* keys; // shown on the right, or empty
    int key;
    bool is_enabled;
};

// A menu at the place of the mouse. Returns a key, or 0 if nothing was chosen.
int dialog_menu(int column, int row, const struct Choice* choices, int count);
