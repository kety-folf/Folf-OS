#pragma once

#include "tasks.h"

#include <stdbool.h>
#include <stdint.h>

// The parts of /proc, for linux_proc.c and linux_proc_text.c. What others need is in
// linux_calls.h.

// A text that gets longer. Free the data at the end. Without memory, the rest is missing.
struct Text {
    char* data;
    uint32_t size;
    uint32_t room;
};

void text_add(struct Text* text, const char* part);
void text_add_data(struct Text* text, const char* data, uint32_t size);
void text_add_number(struct Text* text, uint64_t number);
void text_add_line(struct Text* text, const char* before, uint64_t number, const char* after);

// The files about the computer. Those in the same folder are next to each other.
struct SystemFile {
    const char* name;
    void (*write)(struct Text* text);
};

#define NUM_SYSTEM_FILES 11
extern const struct SystemFile system_files[NUM_SYSTEM_FILES];

// The files about each program
struct ProgramFile {
    const char* name;
    void (*write)(struct Text* text, const struct Task* task); // NULL for a link, and for "fd"
    bool is_folder;
};

#define NUM_PROGRAM_FILES 11
extern const struct ProgramFile program_files[NUM_PROGRAM_FILES];

// Threads and the first command line have no folder.
bool proc_is_shown(const struct Task* task);
