#pragma once

#include "list.h"
#include "window.h"

// What was installed. Each package has a text file in /lib/debian with its version, what
// it needs, and all of its files.

#define INSTALLED_FOLDER "/lib/debian"

struct Installed {
    struct Text name;
    struct Text version;
    struct Text needs; // names, with a space after each
    struct Text paths; // one in each line. Folders end with a slash.
    bool is_asked; // someone wanted it, and not only another package
    bool is_finished; // false if something stopped in the middle
    bool is_marked; // for whoever needs it
    struct Installed* next;
};

extern struct Installed* installed_first;

int64_t installed_load();
struct Installed* installed_find(struct Text name);
struct Installed* installed_add(struct Text name);
int64_t installed_save(const struct Installed* installed);
int64_t installed_forget(struct Installed* installed); // doesn't touch its files

bool installed_has_path(const struct Installed* installed, const char* path);
bool installed_has_letters(const struct Installed* installed, const char* path); // also the same capitals
struct Installed* installed_find_path(const char* path);
