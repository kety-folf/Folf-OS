#pragma once

#include "text.h"

// Everything that Debian has: about 70,000 packages.

struct Package {
    struct Text name;
    struct Text version;
    struct Text needs; // like "libc6 (>= 2.38), perl | other"
    struct Text needs_before; // the same, but for its setup scripts too
    struct Text gives; // other names for it
    struct Text file;
    struct Text hash;
    uint64_t size;
    uint64_t disk_size;
    int source; // number of the list it is in
    struct Package* next; // with a name that looks similar
};

// Add a list, which has to stay in memory. The newest version of a package counts.
void list_add(struct Text text, int source);

struct Package* list_find(struct Text name);

// Go through the packages that give something with another name. NULL to start, and
// NULL at the end. Version is which one it gives, or empty.
struct Package* list_next_giver(struct Package* last, struct Text name, struct Text* version);

// Below 0 if a is older, 0 if they are the same, above 0 if a is newer.
int compare_versions(struct Text a, struct Text b);

// One thing in "needs", like "libc6 (>= 2.38)"
struct Need {
    struct Text name;
    struct Text sign; // like ">=", or empty if every version is fine
    struct Text version;
};
struct Need read_need(struct Text text);
bool need_allows(const struct Need* need, struct Text version);
