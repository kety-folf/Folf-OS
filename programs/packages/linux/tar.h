#pragma once

#include "text.h"

// Reads what is in a Debian package.

#define TAR_PATH_SIZE 1024

struct TarItem {
    char path[TAR_PATH_SIZE]; // like "/usr/bin/nano"
    char target[TAR_PATH_SIZE]; // what a link points to, also from the top
    bool is_folder;
    bool is_link;
    const char* data;
    size_t size;
};

// Get the files of a package, unpacked. Returns what is wrong, or NULL.
const char* deb_unpack(const struct Buffer* deb, struct Buffer* tar);

// Get the next thing. Position is 0 to start. Returns 1, 0 at the end, or -1 if it is
// damaged. Things that only work on Linux, like devices, are left out.
int tar_next(const struct Buffer* tar, size_t* position, struct TarItem* item);
