#pragma once

#include "../../lib/files.h"

// Copies, moves and removes files and whole folders. Nothing is ever replaced: if a name is
// already used, a copy becomes "cat (2).png".

#define WORK_STOPPED 1 // by a person
#define WORK_INSIDE_ITSELF 2 // a folder can't go into itself

// What is happening now
struct Progress {
    const char* what; // like "Copying"
    const char* name;
    uint64_t done; // bytes when copying, and otherwise things
    uint64_t total;
};

// work.c calls this again and again, and dialog.c has it. False if it should stop.
bool work_show_progress(const struct Progress* progress);

// Call this before the others. Then count everything, so that the total is known.
void work_start(const char* what);
int64_t work_count(const char* path, bool is_folder, bool is_copying);

// Find out what is in a folder, without changing anything. Adds to what is there already.
struct Contents {
    uint64_t bytes;
    uint64_t files;
    uint64_t folders; // also this one
};
int64_t work_look(const char* path, struct Contents* contents);

// To is the folder that it goes into. All return 0, a problem, or one of the two
// above. What was copied until then stays, and something is only removed once all of it is copied.
int64_t work_copy(const char* path, bool is_folder, const char* to);
int64_t work_move(const char* path, bool is_folder, const char* to);
int64_t work_remove(const char* path, bool is_folder);
