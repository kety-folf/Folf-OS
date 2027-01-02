#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PAGE_SIZE 4096
#define PAGES_FIRST_END 0xC0000000ull // 3 GB. Above this, call pages_grow first.

// Hands out memory in pages of 4 KB. Use memory.h for anything smaller.

// Start with nothing available. Then add the parts that are RAM, and take away
// the parts that are already in use. Only whole pages are added.
void pages_init();
void pages_add(uint64_t start, uint64_t end);
void pages_take(uint64_t start, uint64_t end);

// Make room in the lists for memory up to this address. What was added and handed
// out stays the same. False if there is no memory for the lists.
bool pages_grow(uint64_t end);

// Get some pages in a row, or NULL if there aren't enough. They are not cleared.
void* pages_alloc(uint64_t count);
void* pages_alloc_low(uint64_t count); // below 4 GB, for devices that can't reach more
void* pages_alloc_single(); // one page that isn't taken out of the middle of many free ones
void pages_free(void* start, uint64_t count);

// A part of the memory can be kept for programs: then only this gives it out. Some programs
// cover it with their own memory, so nothing of the kernel may be there (see user_memory.h).
// When it is full, they get other pages, until only so many are left for the kernel. Those are
// the last free ones in memory, so that the kernel can still find many in a row.
void pages_keep_for_programs(uint64_t start, uint64_t end);
void* pages_alloc_for_program(uint64_t keep_free);

// Several programs can have one page, as long as nobody changes it. Each pages_share is for one
// more program, and false if that isn't possible. Give such a page back with pages_release: the
// last one frees it. That also works for pages that were never shared.
bool pages_share(void* page);
bool pages_is_shared(const void* page);
void pages_release(void* page);

uint64_t pages_total();
uint64_t pages_available();
uint64_t pages_available_for_kernel();
