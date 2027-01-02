#pragma once

#include "../../lib/files.h"
#include "../../../src/intf/file_icons.h"

// What is in the folder that is shown, in order.

#define MOST_THINGS 4000

struct Thing {
    const char* name;
    uint64_t size; // megabytes for a drive
    uint32_t date;
    uint8_t kind;
    bool is_marked;
    bool is_read_only;
    bool is_link; // kind is of what it leads to
    bool is_unsure; // the name doesn't say what it is
};

enum Order {
    ORDER_NAME,
    ORDER_SIZE,
    ORDER_DATE,
};

extern struct Thing things[MOST_THINGS];
extern int num_things;
extern bool are_things_missing; // there were too many

// Read a folder, or the list of drives if the path is empty. Returns 0 or a problem.
int64_t things_read(const char* path);

// The size of a file, also if it is too big for what the folder says
uint64_t things_size(const char* folder, const char* name, uint32_t size);

void things_sort(enum Order order, bool is_reversed); // folders always come first

// Look into a file if its name doesn't say what it is. Only for those that are shown,
// because it takes longer.
enum Kind things_look(const char* folder, struct Thing* thing);

// What the start of a file says. KIND_OTHER if it isn't a program or text.
#define START_SIZE 512
enum Kind kind_of_start(const uint8_t* start, int64_t size);

int things_find(const char* name); // -1 if it isn't there. Capital letters don't matter.

bool same_text(const char* a, const char* b); // also without caring about capital letters
char small_letter(char letter);

bool is_folder_kind(enum Kind kind); // also true for drives

// Links to folders look like folders, but removing one must never remove what is in there.
bool is_real_folder(const struct Thing* thing);
