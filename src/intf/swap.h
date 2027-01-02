#pragma once

#include "drives.h"
#include "swap_text.h"

#include <stdbool.h>
#include <stdint.h>

// When the memory is full, pages that programs haven't used for a while go to a file on the
// drive of Folf-OS, and come back when they are needed. user_memory.c decides which ones.
//
// The file is always there while this is on, and never moves. So its sectors are used directly,
// without the file system. That way a page can move at any time, also in the middle of
// something that the file system does.
#define SWAP_PATH "/swapfile"
#define SWAP_NEW_PATH "/swapfile.new" // while it is made
#define SWAP_LEAST_SIZE (64ull << 20)

// ---- The places in the file (swap.c) ----

// Each place is for one page. Place 0 says what the file is.
#define SWAP_MOST_AT_ONCE 16

bool swap_is_on();
uint64_t swap_total(); // pages
uint64_t swap_used();
uint64_t swap_available(); // 0 if no more may go there

// Get up to this many places in a row. Returns how many, and the first one.
uint32_t swap_take(uint32_t most, uint32_t* first);
bool swap_share(uint32_t place); // one more program has it. False if there are too many already.
bool swap_is_shared(uint32_t place);
void swap_give_back(uint32_t place);

// Pages go through here, next to each other.
uint8_t* swap_buffer();
bool swap_write(uint32_t first, uint32_t count);
bool swap_read(uint32_t first, uint32_t count);

// For swap_file.c: where the file is on a disk, piece by piece. What isn't in any piece can't be
// used.
enum SwapProblem swap_open(struct BlockDevice* disk, uint64_t size);
bool swap_add_piece(uint64_t file_sector, uint64_t disk_sector, uint64_t count); // in order
void swap_begin();
void swap_stop_taking(bool is_stopped);
void swap_close();

// ---- The file (swap_file.c) ----

// Use the file if there is one. Call once, when Folf-OS starts from a disk.
void swap_start(struct Drive* drive);

// Make a file of this size, or none if it is 0. This can take a while, and others run meanwhile.
// Tell can be NULL.
enum SwapProblem swap_change(uint64_t size, void (*tell)(uint32_t percent));

uint64_t swap_most_size(); // that fits on the drive
uint64_t swap_good_size(); // for this computer
