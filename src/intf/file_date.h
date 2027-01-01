#pragma once

#include <stdint.h>

// Dates of files as FAT drives keep them: the date in the upper half, and the time in steps
// of two seconds. They go from 1980 to 2107.

uint32_t file_date_from_seconds(uint64_t seconds); // since the start of 1970
uint64_t file_date_to_seconds(uint32_t date);

// The date for a file that changes now.
uint32_t file_date_now();
