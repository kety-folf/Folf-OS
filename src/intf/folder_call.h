#pragma once

#include "location.h"

#include <stdint.h>

// Lets programs look into folders. Programs have this struct too (see
// programs/lib/app.h), so it must never change.
struct FolderItem {
    uint32_t next; // where to continue. 0 to start.
    uint32_t size;
    uint32_t is_folder;
    char name[256];
};

// Get the next thing in a folder. An empty path is the list of drives. Returns 1,
// 0 at the end, or a problem.
int64_t folder_call_next(uint64_t path_address, uint64_t item_address);

// The folder where the files of this person belong. In portable mode that is the top
// of the ram drive.
void folder_find_home(struct Location* location);

// Write a path in full, like "hd0:/home/kety/cat.png". Path address 0 is the folder
// where the files of this person belong.
int64_t folder_call_full_path(uint64_t path_address, uint64_t address, uint64_t size);
