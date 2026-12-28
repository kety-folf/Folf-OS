#pragma once

#include <stdint.h>

// Make mistakes crash straight away instead of damaging memory: the first page
// (NULL pointers) and the page below the stack can't be used, and the kernel's
// code can't be changed. Call after crash_init().
void paging_protect_kernel();
void paging_init_processor(); // for the others: respect that

// Make one more page of the kernel unusable.
void paging_forbid_page(uint64_t address);
