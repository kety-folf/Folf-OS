#pragma once

#include "fat.h"
#include "shared_files.h"

#include <stdbool.h>
#include <stdint.h>

// Memory that several programs have at the same time: when one writes, all others see it.
// It can be a file too. Then the file gets what was written, at the latest when the last
// program is done with it, and reading the file with normal calls always gives the newest.
//
// Nothing is freed while a program has any of it, or while somebody keeps it.
struct SharedMemory;

// Each new one is kept until shared_memory_release(). A file always has the same one. NULL
// if there is no memory left.
struct SharedMemory* shared_memory_new();
struct SharedMemory* shared_memory_of_file(struct SharedFile* file);

// For programs and libraries: what is in a file now. Programs that load the same file get the
// same memory, until the file changes: then the next one gets a new one. Here the file isn't
// kept open, so it can be replaced while a program uses it. NULL if that isn't possible now.
struct SharedMemory* shared_memory_of_loaded(struct SharedFile* file);

// Read a part of the file, if it isn't there yet. Others can run meanwhile.
bool shared_memory_load(struct SharedMemory* memory, struct SharedFile* file, uint64_t first, uint64_t count);

void shared_memory_keep(struct SharedMemory* memory);
void shared_memory_release(struct SharedMemory* memory);

// The real address of a page, or 0 if there is no memory left or the file can't be read.
uint64_t shared_memory_get_page(struct SharedMemory* memory, uint64_t number, bool can_write);

// For user_memory.c: one more program has this page, or one less. This only counts, and
// shared_memory_clean() does the rest, which may take a while.
void shared_memory_add_user(uint64_t page);
void shared_memory_remove_user(uint64_t page);
void shared_memory_clean();

// ---- The swap file ----
//
// What programs loaded never changes, so those pages can go there. Each program lets go of such a
// page by itself, and remembers it as a SharedPage. When nobody has it in its tables, it can leave.
struct SharedPage;

struct SharedPage* shared_memory_let_go(uint64_t page); // it still counts as a user
bool shared_memory_is_loose(const struct SharedPage* page); // nobody has it in its tables
uint64_t shared_memory_address(const struct SharedPage* page);
int shared_memory_find_loose(struct SharedPage** pages, int most);
void shared_memory_left(struct SharedPage* page, uint32_t place); // it is in the swap file now

// This page, if it was loaded and is in the swap file. Otherwise NULL.
struct SharedPage* shared_memory_find_away(struct SharedMemory* memory, uint64_t number);

// Get the first one back in memory, and those of the others that left together with it. False if
// that isn't possible for the first one.
bool shared_memory_get_back(struct SharedPage** pages, int count);

// Use one that is in memory. Returns its real address.
uint64_t shared_memory_use_again(struct SharedPage* page);

// For a program that has let go of it: one more of those, or one less
void shared_memory_add_far_user(struct SharedPage* page);
void shared_memory_remove_far_user(struct SharedPage* page);

// Get some of what is left in the swap file. True if there was any, and is_fine is false if there
// isn't enough memory.
bool shared_memory_bring_back(bool* is_fine);

// A program may write to this page from now on.
void shared_memory_will_change(uint64_t page);

// How many programs have a page, and which memory it belongs to.
uint32_t shared_memory_users(uint64_t page);
struct SharedMemory* shared_memory_find(uint64_t page, uint64_t* number);

// Give a file what was written to its memory.
enum FatResult shared_memory_save(struct SharedFile* file);
enum FatResult shared_memory_save_all(struct SharedMemory* memory); // and also the file itself
bool shared_memory_is_file(const struct SharedMemory* memory);

// For reading and writing files with normal calls, and for making them smaller
void shared_memory_read(const struct SharedFile* file, uint64_t position, uint8_t* data, uint64_t size);
void shared_memory_write(const struct SharedFile* file, uint64_t position, const uint8_t* data, uint64_t size);
void shared_memory_cut(const struct SharedFile* file, uint64_t size);
