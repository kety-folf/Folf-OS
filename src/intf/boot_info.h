#pragma once

#include "graphics.h"

#include <stdbool.h>
#include <stdint.h>

// What GRUB passed to the kernel (see grub.cfg). Our own loader for UEFI passes the same
// things in the same way (see src/uefi).

struct BootFile {
    const uint8_t* data;
    uint32_t size;
};

// Call first, with the address GRUB gave to the kernel.
void boot_info_init(uint64_t address);

// Put the information itself, without the files, in memory that the kernel can always reach.
void boot_info_move();

// Is this one of the words after the kernel's name on the multiboot2 line?
bool boot_info_has_option(const char* option);

// Call a function for each part of memory that is RAM, or that already holds
// something GRUB loaded (files, names of functions, this information).
void boot_info_each_ram(void (*function)(uint64_t start, uint64_t end));
void boot_info_each_used(void (*function)(uint64_t start, uint64_t end));

// Get the name of the function at an address and how far into it that is. NULL
// if unknown.
const char* boot_info_find_function(uint64_t address, uint64_t* offset);

// Where the BIOS's tables start (see acpi.c). NULL if unknown.
const void* boot_info_acpi();

// The screen, if it already shows pixels. That is always so with UEFI, and never with a
// BIOS, so this also tells which of them started the computer. Graphics can be NULL.
bool boot_info_get_screen(struct Graphics* graphics);

// Which sizes the screen can have then, for graphics_get_sizes
int boot_info_get_screen_sizes(uint32_t sizes[GRAPHICS_MOST_SIZES]);

// Go through the programs on the boot disc. Start with *index = 0; false at
// the end.
bool boot_info_next_program(uint32_t* index, const char** name, struct BootFile* file);

// Find a file loaded with "module2 <path> <name>".
bool boot_info_find_file(const char* name, struct BootFile* file);
