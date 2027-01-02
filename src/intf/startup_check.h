#pragma once

#include "drives.h"

// Folf-OS can't check the drive that it runs from while it is in use. So this does it before,
// if the drive wasn't closed properly the last time, and repairs it.
void startup_check(struct Drive* drive);
