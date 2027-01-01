#pragma once

#include "drives.h"

// Replace Folf-OS itself with a newer version. See docs/updates.md.

// Shell command: update, or update back
void command_update(char* what, char* unused);

// Call when an installed Folf-OS has started. Tells about a new version.
void system_update_started(struct Drive* drive);

// What system_update_started said, for the login screen, or NULL.
const char* system_update_notice();

// Call when someone has logged in. That needs the disk, screen and keyboard, so
// a new version works well enough to keep.
void system_update_works(struct Drive* drive);
