#pragma once

#include <stdint.h>

// The command "swap", and the calls for Settings. programs/lib/swap.h has the same struct.

struct SwapDetails {
    uint32_t may_change; // only admins can
    uint32_t is_installed;
    uint64_t size; // bytes, or 0 if it is off
    uint64_t used;
    uint64_t most_size; // that fits on the drive
    uint64_t good_size; // for this computer
};

// Returns 0 or a problem. Without is_all, the last two are left out, as they take longer.
int64_t swap_call_get(uint64_t address, uint64_t size, uint64_t is_all);

// A size of 0 switches it off. Returns a SwapProblem.
int64_t swap_call_change(uint64_t size);

void command_swap(char* what, char* size);
