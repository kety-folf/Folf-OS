#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The memory of the current task's program. Programs see only this; the
// kernel's own memory is off limits to them.
//
//   USER_START         the program's code and data
//   USER_HEAP_START    memory it asks for while running
//   USER_STACK_END     its stack, which grows down from here
#define USER_START 0x8000000000
#define USER_IMAGE_END (USER_START + 0x4000000) // 64 MB
#define USER_HEAP_START (USER_START + 0x10000000)
#define USER_HEAP_END (USER_START + 0x50000000) // 1 GB
#define USER_STACK_END (USER_START + 0x7FFFF000)
#define USER_STACK_SIZE (256 * 1024)

// Call once on every processor.
void user_memory_init_processor();

// Start with no memory. Free everything with user_memory_destroy().
void user_memory_create();
void user_memory_destroy();

// Use the memory of another task. Returns a number for the old memory, to
// switch back to it later. 0 is no memory at all.
uint64_t user_memory_switch(uint64_t memory);

// Add one page, filled with zeros. If it exists already, it only gains the
// permissions. Returns where the kernel can write to it, or NULL if there is
// no memory left.
uint8_t* user_memory_add_page(uint64_t address, bool can_write, bool can_run);

// Can the program use all of this memory? Always check this before using an
// address that came from a program.
bool user_memory_check(uint64_t address, uint64_t size, bool can_write);

// Copy text from a program. False if it can't be read or doesn't fit.
bool user_memory_copy_text(uint64_t address, char* text, size_t size);
