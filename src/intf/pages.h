#pragma once

#include <stdint.h>

#define PAGE_SIZE 4096

// Hands out memory in pages of 4 KB. Use memory.h for anything smaller.

// Start with nothing available. Then add the parts that are RAM, and take away
// the parts that are already in use. Only whole pages are added.
void pages_init();
void pages_add(uint64_t start, uint64_t end);
void pages_take(uint64_t start, uint64_t end);

// Get some pages in a row, or NULL if there aren't enough. They are not cleared.
void* pages_alloc(uint64_t count);
void pages_free(void* start, uint64_t count);

uint64_t pages_total();
uint64_t pages_available();
