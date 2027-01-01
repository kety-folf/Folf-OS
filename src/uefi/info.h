#pragma once

#include <stdbool.h>
#include <stdint.h>

// Makes the list that tells the kernel everything, in the format of GRUB (multiboot2).
// boot_info.c reads it.

struct LoadedFile {
    const uint8_t* data;
    uint32_t size;
};

bool info_start();
uint32_t info_address();

// These do nothing once the list is full, which info_add_file notices.
void info_add_options(const char* options);
bool info_add_file(const struct LoadedFile* file, const char* name);
void info_add_sections(const void* sections, uint32_t count, uint32_t section_size, uint32_t names);
void info_add_acpi(const void* pointer, bool is_new);
void info_add_screen(uint64_t address, uint32_t width, uint32_t height, uint32_t row_length);

// Sizes the screen can have: width | height << 16. In any order.
void info_add_screen_size(uint32_t size);
void info_finish_screen();

// Last, from low to high addresses if possible.
void info_add_memory(uint64_t start, uint64_t size, uint32_t kind);
void info_finish();
