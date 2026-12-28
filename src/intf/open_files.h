#pragma once

#include <stdbool.h>
#include <stdint.h>

// Files that the running program is using. Results below 0 are problems.
#define PROBLEM_BAD_FILE -50
#define PROBLEM_TOO_MANY_FILES -51
#define PROBLEM_BAD_ADDRESS -52
#define PROBLEM_BAD_CALL -53
#define PROBLEM_BAD_PATH -54
#define PROBLEM_IN_USE -55

const char* problem_text(int64_t problem);

// Open a file to read it, or make a new one to write. Returns its number.
int64_t open_files_open(const char* path);
int64_t open_files_create(const char* path);

// Returns how much was read or written; 0 is the end of the file.
int64_t open_files_read(uint64_t number, uint8_t* data, uint64_t size);
int64_t open_files_write(uint64_t number, const uint8_t* data, uint64_t size);

// A new file only exists once it is closed.
int64_t open_files_close(uint64_t number);

int64_t open_files_remove(const char* path);

// Close everything. New files are thrown away unless told to keep them.
void open_files_close_all(bool keep_new);
