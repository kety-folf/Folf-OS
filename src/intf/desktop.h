#pragma once

#include <stdbool.h>
#include <stdint.h>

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
// wrong if it can't start, or NULL. After signing out, the screen can still be open (see
// gui.h).
const char* desktop_run(enum DesktopEnd* end);

bool desktop_is_running();

// Draw again after the background has changed.
void desktop_show_background();

// Use another size of the screen (see screen_size.h) for some seconds. Ending that says
// if it is good; otherwise the old size comes back. False if there was no trial.
void desktop_try_size(uint32_t size);
bool desktop_end_trial(bool is_good);

// For a program: open a window with another program, which can get the path of a file or
// folder. Both can be up to PATH_SIZE. False if there is no desktop.
bool desktop_open_window(const char* program, const char* file);

// For a command line in a window: leave the desktop.
void desktop_end(enum DesktopEnd end);

// Show the crash screen, also during the login, without needing anything else to work.
// Does nothing in text mode.
void desktop_show_crash();
