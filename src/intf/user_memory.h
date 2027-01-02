#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The memory of the current task's program. Programs see only this; the
// kernel's own memory is off limits to them.
//
//   USER_START         the program's code and data
//   USER_LOADER_START  what adds shared libraries, for some Linux programs
//   USER_HEAP_START    memory it asks for while running
//   USER_STACK_END     its stack, which grows down from here
//
// Most of these programs for Linux can be anywhere. But some have a fixed address, usually
// 4 MB, where the kernel has memory too. They get a low part, from USER_LOW_START on. Only
// for such a program it is instead of the kernel's memory there, and that is why pages.h
// keeps the real memory at those addresses for programs.
#define USER_START 0x8000000000
#define USER_IMAGE_END (USER_START + 0x4000000) // 64 MB
#define USER_LOADER_START USER_IMAGE_END
#define USER_LOADER_END (USER_LOADER_START + 0x1000000) // 16 MB
#define USER_HEAP_START (USER_START + 0x10000000)
#define USER_HEAP_END (USER_START + 0x1010000000) // 64 GB. Linux programs also use what is above.
#define USER_STACK_END (USER_START + 0x3FFFFFF000)
#define USER_LOW_START 0x400000ull
#define USER_LOW_SIZE 0x4000000ull // 64 MB, less with a small memory, and nothing below 64 MB
#define USER_STACK_SIZE (256 * 1024)
#define USER_LINUX_STACK_SIZE (1024 * 1024)

// Decide how big the low part can be, and keep that memory for programs.
void user_memory_keep_low();
uint64_t user_memory_low_end();

// Give the current program a low part. False if there is no memory left.
bool user_memory_add_low();

// The kernel's own list of memory has changed. Programs with a low part have a copy.
void user_memory_kernel_changed();

// Call once on every processor.
void user_memory_init_processor();

// Start with no memory. Free everything with user_memory_destroy().
void user_memory_create();
void user_memory_destroy();

// Make a copy of all memory of the current program. Returns its number, as below, or 0
// if there isn't enough. Others can run meanwhile. Both have the same pages until one of them
// writes to a page: then it gets its own.
//
// After it, call user_memory_copy_done when the new program has its memory, or before it is freed.
// Until then the kernel remembers that there are two, for pages that go to the swap file.
uint64_t user_memory_copy();
void user_memory_copy_done();

// The same when a task uses other memory for a while: this is its own. 0 when it has that again.
void user_memory_put_aside(uint64_t memory);

// ---- When there isn't enough memory (see swap.h) ----

// Get a page for programs. If there is none left, pages that weren't used lately go to the swap
// file first. NULL if that isn't possible either.
void* user_memory_take_page();
void* user_memory_take_page_back(); // the same for something that is in the swap file already
bool user_memory_has_room_back(); // is there memory for that when nothing else leaves?
uint64_t user_memory_room(); // pages that programs can still get, with the swap file

// Bring all of it back from the swap file. False if there isn't enough memory for that.
bool user_memory_bring_back();

// Before a disk reads or writes memory of the current program: get all of it, and keep it where
// it is. False if the program can't use it. Anything else than memory of the program is fine.
bool user_memory_hold(uint64_t address, uint64_t size, bool can_write);
void user_memory_let_go();

// Use the memory of another task. Returns a number for the old memory, to
// switch back to it later. 0 is no memory at all.
uint64_t user_memory_switch(uint64_t memory);

// The number of the memory in use, for another thread of the same program.
uint64_t user_memory_current();

// How many pages belong to one of these numbers?
uint64_t user_memory_count(uint64_t memory);
uint64_t user_memory_of_processor(int number); // what it uses now

// Add one page, filled with zeros. If it exists already, it only gains the
// permissions. Returns where the kernel can always write to it, or NULL if there is
// no memory left.
uint8_t* user_memory_add_page(uint64_t address, bool can_write, bool can_run);

// ---- For Linux programs, which decide more themselves ----

// Give one page exactly these permissions. If there is no page yet, it is added,
// filled with zeros. Without any permissions, its place is only kept free. False if
// there is no memory left. Call user_memory_changed() when done.
bool user_memory_set_page(uint64_t address, bool can_read, bool can_write, bool can_run);

// Give pages these permissions without using memory yet: each one is added when the program
// touches it, or when user_memory_check looks at it. Pages that are there already keep what is
// in them. This does at most 2 MB, up to the next multiple of that, and returns where it ended.
// 0 if there is no memory left.
uint64_t user_memory_promise(uint64_t start, uint64_t end, bool can_read, bool can_write, bool can_run);

// The program touched this. Add the page if it was promised, or copy it if it is still the same
// one as that of another program. False if neither was the reason, or there is no memory left.
bool user_memory_keep_promise(uint64_t address, uint64_t error_code);

// Throw away what is in these pages, so that they are full of zeros. Returns where it ended, like
// above. Shared pages stay as they are.
uint64_t user_memory_empty(uint64_t start, uint64_t end);

// Is all of this in the parts of memory that the current program can have?
bool user_memory_is_place(uint64_t address, uint64_t size);

// Pages next to each other that can be used in the same way
struct MemoryPart {
    uint64_t start;
    uint64_t end;
    bool can_read;
    bool can_write;
    bool can_run;
};

// Find the part after this one, in any memory. Start with everything 0. False at the end.
bool user_memory_next_part(uint64_t memory, struct MemoryPart* part);

// Put a page of shared memory in a free place (see shared_memory.h). If it must not change,
// the program can't get the right to write to it later either.
bool user_memory_set_shared(uint64_t address, uint64_t page, bool can_read, bool can_write, bool can_run, bool is_protected);

// The same, but others never see what this program writes: then it gets its own page.
bool user_memory_set_loaded(uint64_t address, uint64_t page, bool can_read, bool can_write, bool can_run);

// The same for one that is in the swap file, which stays there until the program touches it
struct SharedPage;
bool user_memory_set_loaded_away(uint64_t address, struct SharedPage* page, bool can_read, bool can_write, bool can_run);

// The real address of something in shared memory, or 0 if it isn't shared.
uint64_t user_memory_find_shared(uint64_t address);
bool user_memory_is_protected(uint64_t address);

// Where the kernel can always use a real page.
uint8_t* user_memory_reach(uint64_t page);

// Is there a page here, or is its place kept free?
bool user_memory_is_taken(uint64_t address);

// Find a place that isn't taken. 0 if there is none.
uint64_t user_memory_find_free(uint64_t start, uint64_t end, uint64_t size);

// Free everything in a place.
void user_memory_remove(uint64_t start, uint64_t end);

// The CPU remembers pages, so tell it to look again. That includes other processors which
// run threads of this program.
void user_memory_changed();

// Can the program use all of this memory? Always check this before using an
// address that came from a program.
bool user_memory_check(uint64_t address, uint64_t size, bool can_write);

// A thread of the current program got a page fault. Is the page fine now, because another
// thread has just changed it? Then it can try again.
bool user_memory_is_fine(uint64_t address, uint64_t error_code);

// The kernel itself got one: another thread removed memory that a call was using. Put
// something there, so that the call can finish. False if that isn't what happened.
bool user_memory_replace_lost(uint64_t address);

// Copy text from a program. False if it can't be read or doesn't fit.
bool user_memory_copy_text(uint64_t address, char* text, size_t size);
