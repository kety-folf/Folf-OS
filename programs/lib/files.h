#pragma once

#include "window.h"

// More for programs that work with files and folders, like the file explorer. This needs
// Folf-OS 2.0 or newer. All paths are as in full_path, and results below 0 are problems.

#define PROBLEM_EXISTS -2
#define PROBLEM_OTHER_PLACE -66 // can't be moved there in one step, so copy it

// ---- Looking ----

#define FOLDER_AT_ONCE 16

struct FolderDetails {
    uint32_t size; // FILE_IS_BIG if it doesn't fit, and then ask file_size
    uint32_t date; // see file_date_text
    uint32_t is_folder;
    uint32_t is_read_only;
    char name[256];
};

struct DriveDetails {
    uint32_t megabytes;
    uint32_t is_yours; // the files of this person belong here
    char name[8]; // like "hd0"
    char device[48];
};

// Get the next things in a folder. Next is 0 to start, and then left alone. Returns how
// many there are now, and 0 at the end.
int64_t folder_details(const char* path, uint32_t* next, struct FolderDetails items[FOLDER_AT_ONCE]);

#define FILE_IS_BIG UINT32_MAX
int64_t file_size(const char* path); // bytes, or a problem. Needs Folf-OS 2.7.

bool drive_details(int number, struct DriveDetails* drive); // false if there are no more
int64_t drive_free(int number); // bytes, or a problem. Takes long for a big drive.

#define DATE_TEXT_SIZE 20
void file_date_text(uint32_t date, char text[DATE_TEXT_SIZE]); // "2 Jan 2027  03:14"

const char* problem_name(int64_t problem); // like "the disk is full"

// ---- Changing ----

int64_t folder_make(const char* path);
int64_t path_remove(const char* path); // a file, or an empty folder

// Give something another name, or move a file on the same drive. Never replaces anything.
int64_t path_rename(const char* from, const char* to);

// ---- Windows ----

// Open a window with a program, which gets the path of a file. That can be empty.
bool window_open(const char* program, const char* file);

// Get more than the normal keys and clicks. With the control keys, Ctrl+A is 1 and so on,
// and Ctrl+C no longer stops the program.
#define ASK_RIGHT_CLICKS 1
#define ASK_CONTROL_KEYS 2
bool window_ask_for(int what);

struct Click {
    int column;
    int row;
    bool is_right;
    bool is_double;
};

// After window_read_key gave the key of an area: where and how it was clicked.
struct Click window_last_click();

bool key_is_down(int key); // see keys.h
