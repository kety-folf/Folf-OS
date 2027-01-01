#pragma once

#include <stdbool.h>
#include <stdint.h>

// Reads program files, which are in the ELF format like on Linux.

struct ElfPart {
    uint64_t address; // where the program expects it
    uint64_t size; // in memory; anything after the data is zeros
    const uint8_t* data;
    uint64_t data_size;
    bool can_write;
    bool can_run;
};

// Check that a file is a program for this computer. Every part, and the place
// to start, must be between two addresses. Movable programs can be put anywhere, so
// their addresses are counted from wherever that is.
bool elf_check(const uint8_t* file, uint64_t size, bool is_movable, uint64_t lowest, uint64_t highest, uint64_t* start);

// Go through the parts of a checked file. Start with *index = 0; false at the
// end.
bool elf_next_part(const uint8_t* file, uint32_t* index, struct ElfPart* part);

// ---- For Linux programs ----

// Does a checked file want another program, the loader, to add its shared libraries?
// The path of the loader is NULL if it is damaged.
bool elf_needs_loader(const uint8_t* file, uint64_t size, const char** path);

// The address of the list of parts, once the program is in memory. Linux programs
// want to read it. 0 if it isn't there.
uint64_t elf_find_part_list(const uint8_t* file, uint32_t* count);
