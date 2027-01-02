#pragma once

#include "drives.h"

#include <stdbool.h>
#include <stddef.h>

#define PATH_SIZE 256

// A place on a drive. The path always starts with "/" and has no "." or "..".
struct Location {
    struct Drive* drive;
    char path[PATH_SIZE];
};

// The folder that the current task is in.
struct Location* location_current();

// Turn what was typed ("notes.txt", "../a", "hd0:/games") into a location.
// Returns what is wrong with it, or NULL if it is fine.
//
// This is the only place where links are followed. They stay on their own drive, and a path
// that starts with "/" is from the top of that.
const char* location_find(const char* text, struct Location* location);

// The same, but if the last part is a link, it is about the link itself. For everything that
// changes names.
const char* location_find_name(const char* text, struct Location* location);

extern const char location_loop[]; // what is wrong, if a link leads to itself
extern const char location_not_folder[];
extern const char location_not_allowed[];

// Add one name to a path. "." does nothing and ".." goes up a folder. False if
// it gets too long.
bool location_add(char path[PATH_SIZE], const char* name, size_t name_length);
