#pragma once

#include "../../lib/folf.h"

// The text that is being changed, all in one piece, and how to undo the changes.

#define BUFFER_MOST (16 * 1024 * 1024)

extern uint8_t* buffer_text;
extern size_t buffer_size;
extern int buffer_lines; // at least 1

// Start with an empty text. False if there isn't enough memory.
bool buffer_start();

// Make sure that this much more fits. What is there stays, and new memory comes after it, so
// this can also be used to put something behind the text for a while.
bool buffer_make_room(size_t more);

// Read a file instead. Returns 0 or a problem, and then the text is empty.
#define BUFFER_TOO_BIG -1000
int64_t buffer_read(const char* path);

// Put something in the place of a part. False if there isn't enough memory. What is added may
// be behind the text, if at least the same size is free before it.
bool buffer_change(size_t place, size_t removed, const uint8_t* added, size_t size);

// Start a new step: what comes now is undone on its own.
void buffer_end_step();

// Returns where the change was, or -1 if there is nothing.
int64_t buffer_undo();
int64_t buffer_redo();
bool buffer_can_undo();
bool buffer_can_redo();

bool buffer_is_saved(); // nothing is different from the file
void buffer_set_saved();

int buffer_count_lines(size_t start, size_t end); // how many end between these
