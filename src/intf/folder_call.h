#pragma once

#include "location.h"

#include <stdint.h>

// Lets programs look into folders. Programs have this struct too (see
// programs/lib/app.h), so it must never change.
struct FolderItem {
    uint32_t next; // where to continue. 0 to start.
    uint32_t size; // or the most that fits, if it is bigger
    uint32_t is_folder;
    char name[256];
};

// Get the next thing in a folder. An empty path is the list of drives. Returns 1,
// 0 at the end, or a problem.
int64_t folder_call_next(uint64_t path_address, uint64_t item_address);

// The same with more about each thing, and several at once, which is much faster. Programs
// have these two as well (see programs/lib/files.h).
#define FOLDER_AT_ONCE 16

// A link counts as a file, so that programs don't walk in circles. What it leads to gives the
// size and date. These are added to is_read_only.
#define FOLDER_LINK 2
#define FOLDER_LINK_TO_FOLDER 4

struct FolderDetails {
    uint32_t size;
    uint32_t date; // see file_date.h
    uint32_t is_folder;
    uint32_t is_read_only; // and more, as below
    char name[256];
};

struct DriveDetails {
    uint32_t megabytes;
    uint32_t is_yours; // the files of this person belong here
    char name[8];
    char device[48]; // like "VMware Virtual SATA Hard Drive"
};

// Put up to FOLDER_AT_ONCE of them in items. next is a uint32_t: where to continue, and 0
// to start. Returns how many there were, and 0 at the end.
int64_t folder_call_read(uint64_t path_address, uint64_t next_address, uint64_t items_address);

// How many bytes a file has, also if that doesn't fit above
int64_t folder_call_size(uint64_t path_address);

// 1, or 0 if there is no drive with this number.
int64_t folder_call_drive(uint64_t number, uint64_t address);

// How many bytes are free on a drive
int64_t folder_call_free(uint64_t number);

int64_t folder_call_make(uint64_t path_address);

// Remove a file or an empty folder.
int64_t folder_call_remove(uint64_t path_address);

// Change a name, or also move a file on the same drive. Never replaces anything.
// PROBLEM_OTHER_PLACE if it has to be copied instead.
int64_t folder_call_rename(uint64_t from_address, uint64_t to_address);

// The folder where the files of this person belong. In portable mode that is the top
// of the ram drive.
void folder_find_home(struct Location* location);

// Write a path in full, like "hd0:/home/kety/cat.png". Path address 0 is the folder
// where the files of this person belong.
int64_t folder_call_full_path(uint64_t path_address, uint64_t address, uint64_t size);
