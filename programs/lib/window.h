#pragma once

#include "app.h"

// For programs with buttons and pictures in their window. Draw everything, then
// call window_show. The mouse works by itself: a click on a button gives its key.

#define PATH_SIZE 256
#define CELL_WIDTH 8 // pixels
#define CELL_HEIGHT 16

extern int window_columns;
extern int window_rows;

bool window_start(); // false if this Folf-OS can't do this

// ---- Drawing ----

void window_clear(const char* title); // start again, with a title at the top
void window_text(int column, int row, const char* text, enum Color color, enum Color background);
void window_row(int row, const char* text, enum Color color, enum Color background); // all of it

// A click in an area gives this key. Returns false if there are too many.
bool window_area(int column, int row, int columns, int rows, int key);

// Returns the column for the next one.
int window_button(int column, int row, const char* text, int key, bool is_chosen);

// Show pixels (0xRRGGBB) on top of the text. Only once, until the next clear.
void window_pixels(int column, int row, int columns, int rows, const uint32_t* pixels);

void window_show();

// ---- Keys ----

// Wait for a key, or the key of something that was clicked.
int window_read_key();

// Let someone type something in the last row. False if they pressed Esc.
bool window_ask(const char* question, char* answer, size_t size);

// ---- Folders and the desktop ----

struct FolderItem {
    uint32_t next; // where to continue. 0 to start.
    uint32_t size;
    uint32_t is_folder;
    char name[256];
};

// Get the next thing in a folder. An empty path is the list of drives. Returns 1,
// 0 at the end, or a problem.
int64_t folder_next(const char* path, struct FolderItem* item);

// Write a path in full, like "hd0:/home/kety/cat.png". NULL is the folder where
// the files of this person belong.
bool full_path(const char* path, char full[PATH_SIZE]);

bool desktop_get_size(int* width, int* height); // false in text mode
bool desktop_set_background(uint32_t color, const uint32_t* pixels, int width, int height); // pixels can be NULL
