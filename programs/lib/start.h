#pragma once

#include "folf.h"

// Start other programs, and read from and print to files and other programs. This
// needs Folf-OS 1.4 or newer.
//
// In the command line, "first | second" gives the second program what the first one
// prints, and "first > file" puts it in a file. print() always goes to the right
// place by itself. To read what comes in, use read_input() instead of read_key().

// ---- Input and output ----

// Read what there is, at least one byte. 0 means the end. From the keyboard, it gives
// one line at a time, and Ctrl+D is the end. Size must be at least 2.
int64_t read_input(void* data, size_t size);

bool input_is_keyboard();
bool output_is_screen();

// For messages that must be seen, even if the rest goes to a file.
void print_on_screen(const char* text);

// ---- Other programs ----

#define SAME_AS_MINE -1

// The result of program_wait if it didn't end by itself
#define PROGRAM_STOPPED 1000
#define PROGRAM_CRASHED 1001

// Start a program. The first word is its name, and there can be 16. Returns its
// number, or a problem. It runs at the same time as this one. Ctrl+C stops both.
int program_start(char** words, int count);

// The same, but with pipes instead of the input and output of this program, or
// SAME_AS_MINE.
int program_start_with(char** words, int count, int input, int output);

// Wait until it has ended. Returns what its main function returned (0 to 255), or one
// of the two above. This can be done only once for each program.
int program_wait(int number);
bool program_is_running(int number);
int program_stop(int number);

// Make a pipe. Use file_read on the first end, and file_write on the second. After
// giving an end to a program, close it with file_close. Otherwise the reader never
// gets to the end, because you could still write something.
int pipe_make(int* reader, int* writer);
