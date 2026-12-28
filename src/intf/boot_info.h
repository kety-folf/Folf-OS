#pragma once

#include <stdbool.h>
#include <stdint.h>

// Files and options that GRUB passed to the kernel (see grub.cfg).

struct BootFile {
    const uint8_t* data;
    uint32_t size;
};

// Call first, with the address GRUB gave to the kernel.
void boot_info_init(uint64_t address);

// Is this exactly what comes after the kernel's name on the multiboot2 line?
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

// Go through the programs on the boot disc. Start with *index = 0; false at
// the end.
bool boot_info_next_program(uint32_t* index, const char** name, struct BootFile* file);

// Find a file loaded with "module2 <path> <name>".
bool boot_info_find_file(const char* name, struct BootFile* file);
