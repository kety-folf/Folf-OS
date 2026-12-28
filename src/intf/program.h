#pragma once

#include "cpu_state.h"
#include "fat.h"
#include "location.h"

#define MAX_ARGUMENTS 16

// Copy the programs from the boot disc into /programs on a drive.
enum FatResult program_copy_all(struct FatVolume* volume);

// Find the program for a name that was typed: a path, or just the name of
// something in this folder or in /programs. False if there isn't one.
bool program_find(const char* name, struct Location* location);

// Run a program until it ends. The first argument is its name.
void program_run(const struct Location* location, int argc, char** argv);

// Stop the program that is running.
__attribute__((noreturn)) void program_exit(int code);
__attribute__((noreturn)) void program_stop(); // because of Ctrl+C
__attribute__((noreturn)) void program_crashed();

// The name of the program that is running.
const char* program_name();

// Give the program more memory. Returns its address, or 0 if there is none.
uint64_t program_grow(uint64_t size);
