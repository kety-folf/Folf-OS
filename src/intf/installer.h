#pragma once

// Different on every installed disk
#define DISK_ID_PATH "/boot/disk.id"
#define DISK_ID_SIZE 32

#include <stdbool.h>

// Ask which disk to use, then erase it and install Folf-OS. Returns if the
// user cancels or it fails; restarts the computer if it works. Call
// drives_init() again afterwards, since a disk may have been erased.
void installer_run();
