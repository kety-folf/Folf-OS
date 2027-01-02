#pragma once

#include "files.h"

// Copy and paste, also between windows, and files that are dragged with the mouse. This needs
// Folf-OS 2.8 or newer.

#define CLIPBOARD_TEXT 1
#define CLIPBOARD_FILES 2 // instead of a text
#define CLIPBOARD_DRAGGED 3 // files that the mouse holds

// Files are: 1 if they will be moved and otherwise 0, then the path of their folder, and then
// each name, with a '/' after that of a folder. All texts end with a 0.

// Returns 0 or a problem. Size 0 only forgets what was there. To let someone drag files, put
// them in CLIPBOARD_DRAGGED when they are clicked.
int64_t clipboard_put(int kind, const void* data, size_t size);

// Copies as much as fits. Returns the whole size, 0 if there is nothing of this kind, or a
// problem.
int64_t clipboard_get(int kind, void* data, size_t room);

// More to ask for with window_ask_for. They give the keys in keys.h with the same names, and
// window_last_click says where the mouse is.
#define ASK_WHEEL 4
#define ASK_DROPS 8
#define ASK_HELD 16
#define ASK_CLOSE 32 // while something isn't saved

// After KEY_DROP: was it on the desktop? Only the window that the files are from gets that.
bool clipboard_is_on_desktop();
