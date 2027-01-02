#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PAGING_MOST_MEMORY 0x7FC0000000ull // 511 GB. Then there is 1 GB for picture_memory.h, and then programs.

// Make mistakes crash straight away instead of damaging memory: the first page
// (NULL pointers) and the page below the stack can't be used, and the kernel's
// code can't be changed. Call after crash_init().
void paging_protect_kernel();
void paging_init_processor(); // for the others: respect that

// Let the CPU collect several pixels before sending them to the video card.
// Also makes it reachable if it is above 4 GB. False if that isn't possible.
bool paging_speed_up_screen(uint64_t address, uint64_t size);

// Make the controls of a device reachable, without remembering what was there. False if
// that isn't possible.
bool paging_add_device(uint64_t address, uint64_t size);

// Make a part of memory above 3 GB reachable, and add it to pages.h. What is below
// that is left out.
void paging_add_memory(uint64_t start, uint64_t end);

// Make one more page of the kernel unusable.
void paging_forbid_page(uint64_t address);
