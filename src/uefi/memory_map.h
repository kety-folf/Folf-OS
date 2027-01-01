#pragma once

#include "uefi.h"

void memory_init(struct BootServices* boot);

// Get memory that the kernel can use: below 4 GB, and not where the kernel goes. NULL if
// there is none.
void* memory_take(uint64_t size);
void* memory_take_for_code(uint64_t size);

// Will this part be free once UEFI has ended?
bool memory_is_usable(uint64_t start, uint64_t end);

// Stop UEFI, and tell the kernel which memory there is.
bool memory_end_uefi(Handle image);
