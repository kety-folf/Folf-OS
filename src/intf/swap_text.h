#pragma once

#include <stdbool.h>
#include <stdint.h>

// What can go wrong with the swap file. Programs use this too: the same enum is in
// programs/lib/swap.h.
enum SwapProblem {
    SWAP_FINE,
    SWAP_IS_PORTABLE,
    SWAP_BAD_DRIVE,
    SWAP_NO_SPACE,
    SWAP_NO_MEMORY,
    SWAP_STILL_NEEDED,
    SWAP_BAD_SIZE,
    SWAP_DISK_ERROR,
    SWAP_STOPPED,
    SWAP_IS_CHANGING,
    SWAP_ONLY_ADMINS,
};

const char* swap_problem(enum SwapProblem problem);

// Read a size such as "512M" or "2G", in bytes. 0 if it is something else.
uint64_t swap_read_size(const char* text);
