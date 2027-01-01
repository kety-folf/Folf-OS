#pragma once

#include "info.h"

// The kernel is made for one address (see linker.ld). Everything else stays out of these
// 32 MB.
#define KERNEL_START 0x100000
#define KERNEL_MOST_END 0x2100000

bool kernel_file_init();

// Look at the ELF file, and plan where its parts go. False if it is damaged. The file
// must stay in memory.
bool kernel_file_read(const struct LoadedFile* file);

// Is the memory free that it needs?
bool kernel_file_has_room();

// Call after UEFI has ended.
__attribute__((noreturn)) void kernel_file_start();
