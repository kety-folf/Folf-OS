#pragma once

#include "boot_info.h"
#include "drives.h"

#include <stdbool.h>

// Find the drive that Folf-OS was started from. It isn't enough to look for one with
// Folf-OS on it: anyone could put a copy on another disk, with their own accounts, to get
// around the permissions on this one. So it must have the same ID file that the loader
// gave us.
//
// On exFAT, Folf-OS has two drives. The one with the files is *installed. *startup has what
// the computer needs to start: the kernels and the choice between them. Otherwise both are
// the same drive. False if they aren't there (yet).
bool startup_drive_find(const struct BootFile* id, struct Drive** startup, struct Drive** installed);
