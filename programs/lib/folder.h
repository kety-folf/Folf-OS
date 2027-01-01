#pragma once

#include "window.h"

// The folders and pictures in a folder, in order.

#define MAX_FOLDER_ITEMS 1000

struct Item {
    bool is_folder;
    const char* name;
};

extern struct Item folder_items[MAX_FOLDER_ITEMS];
extern int num_folder_items;

// Read a folder, or the list of drives if the path is empty. Returns 0 or a
// problem.
int64_t folder_read(const char* path);

// Go into a folder, or up with "..". Above a drive is the list of drives. False
// if the path gets too long.
bool folder_go(char path[PATH_SIZE], const char* name);

const char* path_name(const char* path); // the part after the last slash

// Let someone choose a picture, starting in this folder. Then the path is the
// picture. False if they didn't want any.
bool folder_choose(const char* title, char path[PATH_SIZE]);
