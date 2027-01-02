#pragma once

#include <stdint.h>

// Memory for pictures and other big things that only the kernel uses. It can be anywhere, and
// only its addresses are in a row, so it is there as long as enough single pages are free. If
// there is a swap file, pages of programs go there to make room.
//
// Devices can't use it, because they need the real addresses.

// So many pages must stay free for everything else. NULL if there isn't enough memory. What is
// in there is not cleared.
void* picture_memory_alloc(uint64_t num_pages, uint64_t keep_free);
void picture_memory_free(void* memory, uint64_t num_pages);
