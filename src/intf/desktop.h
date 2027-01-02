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

// Windows whose programs draw every pixel (see pixel_windows.h, which also checks what
// programs ask for). They have the same frame as all others. The owner is the first thread of
// a program, and can only use its own windows. What the window became is written back.
struct Task;
struct PixelWindow;
struct PixelPart;
struct PixelEvent;
int desktop_open_pixels(struct Task* owner, struct PixelWindow* wanted); // its number, or 0
bool desktop_change_pixels(const struct Task* owner, uint64_t number, struct PixelWindow* wanted, uint32_t what);
bool desktop_show_pixels(const struct Task* owner, uint64_t number, const struct PixelPart* part);
bool desktop_close_pixels(const struct Task* owner, uint64_t number);
void desktop_close_all_pixels(const struct Task* owner);
void desktop_read_pointer(struct PixelEvent* event); // where it is, and what is held down

// Start the X11 server soon, if it isn't running (see x11.h). False without a desktop.
bool desktop_start_x11();

// For a command line in a window: leave the desktop.
void desktop_end(enum DesktopEnd end);

// Show the crash screen, also during the login, without needing anything else to work.
// Does nothing in text mode.
void desktop_show_crash();
