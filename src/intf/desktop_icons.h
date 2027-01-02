#pragma once

#include "gui.h"
#include "location.h"

// The files on the desktop: what is in the folder "Desktop" in the home folder. The icons
// are in columns from the left top.

void desktop_icons_start(); // also makes the folder

// Look for changes, but not more than once a second. True if everything must be drawn again.
bool desktop_icons_update();

int desktop_icons_count();
struct Area desktop_icons_area(int number);
int desktop_icons_find(int x, int y); // or -1

// Draw those that are in this area.
void desktop_icons_draw(const struct Area* area);

// Mark one, or none with -1. Returns which one was marked.
int desktop_icons_mark(int number);

// Let the mouse hold one (see clipboard.h).
void desktop_icons_take(int number);

// What to start when one is opened, and the file that it gets, which can be empty. With -1,
// it is the folder itself.
void desktop_icons_open(int number, char program[PATH_SIZE], char file[PATH_SIZE]);
