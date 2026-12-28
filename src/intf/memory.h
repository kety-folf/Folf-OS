#pragma once

#include <stddef.h>
#include <stdint.h>

// Get memory of any size, or NULL if there isn't enough. It is filled with
// zeros, and can hold any type. Don't use these in interrupt handlers.
void* memory_alloc(size_t size);

// Give it back. NULL is ignored. Crashes with a message if the memory was
// already freed, or if something wrote past its end.
void memory_free(void* memory);

// How much is handed out right now.
uint64_t memory_used();
uint64_t memory_count();
