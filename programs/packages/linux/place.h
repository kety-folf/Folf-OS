#pragma once

#include "window.h"

// Linux has its files in other folders than Folf-OS. The kernel knows this too, so that
// programs find them (see linux_find_system in src/impl/kernel/linux_folders.c).

#define PROGRAM_FOLDER "/usr/bin" // those of Folf-OS are in /programs

// Turn a path like "/usr/sbin/arp" into "/usr/bin/arp". False if it isn't needed here,
// like manuals, or can't have this name.
bool place_find(const char* linux_path, char path[PATH_SIZE]);
