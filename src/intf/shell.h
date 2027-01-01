#pragma once

#include "desktop.h"
#include "drives.h"

#define DESKTOP_WAIT 1500 // ms to choose the text screen instead

// Open the desktop, then read and run commands until someone logs out.
void shell_run(struct Drive* start);

// The same in a window of the desktop, until it closes. Starts with a program,
// unless the name is empty.
void shell_run_window(const char* program, const char* file);

// Sign out, restart or shut down, once there are no windows any more.
void shell_leave(enum DesktopEnd end);

// Call again and again while waiting for a key.
void shell_idle();
