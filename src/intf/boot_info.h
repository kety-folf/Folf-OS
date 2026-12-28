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

// Find a file loaded with "module2 <path> <name>".
bool boot_info_find_file(const char* name, struct BootFile* file);
