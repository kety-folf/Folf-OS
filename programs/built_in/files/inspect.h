#pragma once

#include "../../lib/window.h"

// What people see about a file: names and what belongs to them.

#define MOST_DETAILS 12

struct Detail {
    const char* name;
    char text[PATH_SIZE];
};

struct Details {
    int count;
    struct Detail rows[MOST_DETAILS];
};

// Add an empty text, to put something in with words.h.
char* details_add(struct Details* details, const char* name);

// Look into a file, and add what kind it is and more that depends on that. Files can come from
// strangers, so nothing in them is trusted. Returns 0 or a problem.
int64_t inspect(const char* path, uint32_t size, struct Details* details);
