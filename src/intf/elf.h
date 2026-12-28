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
// to start, must be between two addresses.
bool elf_check(const uint8_t* file, uint64_t size, uint64_t lowest, uint64_t highest, uint64_t* start);

// Go through the parts of a checked file. Start with *index = 0; false at the
// end.
bool elf_next_part(const uint8_t* file, uint32_t* index, struct ElfPart* part);
