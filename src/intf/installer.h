#pragma once

#include <stdbool.h>

// Ask which disk to use, then erase it and install Folf-OS. Returns if the
// user cancels or it fails; restarts the computer if it works. Call
// drives_init() again afterwards, since a disk may have been erased.
void installer_run();
