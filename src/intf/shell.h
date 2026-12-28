#pragma once

#include "drives.h"

// Read and run commands forever, starting on a drive.
void shell_run(struct Drive* start);
