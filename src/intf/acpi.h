#pragma once

#include <stdint.h>

// Ask the BIOS's tables which processors there are. Fills in the ID of each
// and returns how many; 0 if there are no such tables.
int acpi_find_processors(uint8_t* ids, int max);
