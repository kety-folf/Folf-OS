#pragma once

#include "drives.h"

// Open the desktop, then read and run commands until someone logs out.
void shell_run(struct Drive* start);

// The same in a window of the desktop, until it closes. Starts with a program,
// unless the name is empty.
void shell_run_window(const char* program);

// Call again and again while waiting for a key.
void shell_idle();
