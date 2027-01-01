#pragma once

#include <stdint.h>

// What our own programs ask for to read and print somewhere else, and to start other
// programs. Results below 0 are problems (see open_files.h).

// Print on the screen, or wherever this program's output goes.
int64_t program_call_print(uint64_t address, uint64_t size);
int64_t program_call_print_on_screen(uint64_t address, uint64_t size);

// Read one letter, or as much as there is. Without a pipe or file, the second one
// gives a line that is typed.
int64_t program_call_read_key();
int64_t program_call_read_input(uint64_t address, uint64_t size);
int64_t program_call_connections(); // 1: input is the keyboard, 2: output is the screen

int64_t program_call_make_pipe(uint64_t address);
int64_t program_call_start(uint64_t address);
int64_t program_call_wait(uint64_t number);
int64_t program_call_is_running(uint64_t number);
int64_t program_call_stop(uint64_t number);
