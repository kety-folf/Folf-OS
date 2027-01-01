#pragma once

#include <stdbool.h>

// The desktop runs on top of the command line, like the first versions of
// Windows did on DOS. Programs print as usual, but on a screen in memory, which
// the desktop shows in a window.

// Shell command: desktop. Starts it, or goes back to the text screen.
void command_desktop(char* unused1, char* unused2);

// Show what was printed, without needing anything else to work. Does nothing in
// text mode.
void desktop_show_crash();
