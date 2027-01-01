#pragma once

#include <stdbool.h>

// The desktop runs on top of the command line, like the first versions of
// Windows did on DOS. Each window has its own command line, or a program.
// See docs/desktop.md.

enum DesktopEnd {
    DESKTOP_EXIT, // back to the text screen
    DESKTOP_SIGN_OUT,
    DESKTOP_RESTART,
    DESKTOP_SHUT_DOWN,
};

// Run it until someone wants to leave, and close all windows. Returns what is
// wrong if it can't start, or NULL.
const char* desktop_run(enum DesktopEnd* end);

bool desktop_is_running();

// Draw again after the background has changed.
void desktop_show_background();

// For a command line in a window: leave the desktop.
void desktop_end(enum DesktopEnd end);

// Show the crash screen, without needing anything else to work. Does nothing in
// text mode.
void desktop_show_crash();
