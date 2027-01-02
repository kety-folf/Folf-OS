#pragma once

#include "folf.h"

// The swap file of the computer. This needs Folf-OS 3.9 or newer. What it does is explained in
// docs/memory-and-crashes.md.

// The kernel has the same struct (see src/intf/swap_call.h).
struct SwapDetails {
    uint32_t may_change; // only admins can
    uint32_t is_installed;
    uint64_t size; // bytes, or 0 if it is off
    uint64_t used;
    uint64_t most_size; // that fits on the drive
    uint64_t good_size; // for this computer
};

bool swap_details(struct SwapDetails* details, bool is_all); // false if this Folf-OS is too old

// Make a swap file of this size, or none if it is 0. This can take a while. Returns NULL if
// that worked.
const char* swap_change(uint64_t size);

// This is in src/impl/kernel/swap_text.c. It reads "512M" or "2G", and returns 0 for anything else.
uint64_t swap_read_size(const char* text);
