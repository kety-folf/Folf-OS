#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What was copied, for all windows. Programs know these numbers, so they must not change.
#define CLIPBOARD_TEXT 1
#define CLIPBOARD_FILES 2 // instead of a text
#define CLIPBOARD_DRAGGED 3 // files that the mouse holds. Apart from what was copied.

// Files are: 1 if they will be moved and otherwise 0, then the path of their folder, and then
// each name, with a '/' after that of a folder. All texts end with a 0.

#define CLIPBOARD_SIZE (4 * 1024 * 1024)

// False if there isn't enough memory. Size 0 only forgets what was there.
bool clipboard_keep(int kind, const void* data, size_t size);

// NULL if it holds nothing of this kind.
const uint8_t* clipboard_find(int kind, size_t* size);

void clipboard_forget(); // everything, before someone else signs in

// The system calls. The second one returns the whole size, or 0 if there is nothing, and copies
// as much as fits.
int64_t clipboard_call_put(uint64_t kind, uint64_t address, uint64_t size);
int64_t clipboard_call_get(uint64_t kind, uint64_t address, uint64_t room);
