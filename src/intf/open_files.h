#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tasks.h"
#include "fat.h"

// Files that the current task's program is using. Results below 0 are problems.
#define PROBLEM_BAD_FILE -50
#define PROBLEM_TOO_MANY_FILES -51
#define PROBLEM_BAD_ADDRESS -52
#define PROBLEM_BAD_CALL -53
#define PROBLEM_BAD_PATH -54
#define PROBLEM_IN_USE -55
#define PROBLEM_NO_MEMORY -56
#define PROBLEM_WEB -57
#define PROBLEM_NO_DESKTOP -58
#define PROBLEM_NO_READER -59
#define PROBLEM_NO_PROGRAM -60
#define PROBLEM_CANT_START -61
#define PROBLEM_NAME_TAKEN -62
#define PROBLEM_NOBODY -63
#define PROBLEM_NOT_CONNECTED -64
#define PROBLEM_ACCOUNT -65
#define PROBLEM_OTHER_PLACE -66
#define PROBLEM_NO_SOUND -67
#define PROBLEM_TOO_MANY_SOUNDS -68
#define PROBLEM_NET -100 // minus what is wrong, from net.h

const char* problem_text(int64_t problem);

// Turn a result from streams.h or sockets.h into one of these.
int64_t problem_from_stream(int64_t result);

// Call before a program starts. False if there is no memory left.
bool open_files_init(struct Task* task);

// Open a file to read it, or make a new one to write. Returns its number.
int64_t open_files_open(const char* path);
int64_t open_files_create(const char* path);

// Make a pipe. What is written to one of the two files can be read from the other.
int64_t open_files_make_pipe(int32_t* reader, int32_t* writer);

// The end of a pipe or a socket, or NULL if this number is something else.
struct Stream* open_files_get_pipe(uint64_t number, bool is_writer);

// Get a number for a socket.
int64_t open_files_add(struct Stream* socket);

bool open_files_is_open(uint64_t number);

// Returns how much was read or written; 0 is the end of the file.
int64_t open_files_read(uint64_t number, uint8_t* data, uint64_t size);
int64_t open_files_write(uint64_t number, const uint8_t* data, uint64_t size);

// A new file only exists once it is closed.
int64_t open_files_close(uint64_t number);

int64_t open_files_remove(const char* path);

// Is any of our own programs reading this file? Then it must not change.
bool open_files_is_read(const struct Location* location, const struct FatEntry* entry);

// Does any program have this file open? Then it must not be deleted.
bool open_files_is_used(const struct Location* location, const struct FatEntry* entry);

// Is something on this drive open, or being made?
bool open_files_is_drive_used(const struct Drive* drive);

// Close everything when a program ends. New files are thrown away unless told to
// keep them.
void open_files_end(bool keep_new);
