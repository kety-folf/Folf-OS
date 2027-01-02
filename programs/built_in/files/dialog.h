#pragma once

#include "../../lib/dialog.h"
#include "inspect.h"
#include "work.h"

// The boxes that only the file explorer has

void dialog_details(const char* title, const struct Details* details);

struct Choice {
    const char* text;
    const char* keys; // shown on the right, or empty
    int key;
    bool is_enabled;
};

// A menu at the place of the mouse. Returns a key, or 0 if nothing was chosen.
int dialog_menu(int column, int row, const struct Choice* choices, int count);
