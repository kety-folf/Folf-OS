#pragma once

#include "fat.h"
#include "location.h"
#include "tasks.h"

#define MAX_ARGUMENTS 16
#define PROGRAM_KEEP_FREE_PAGES 256 // 1 MB that programs can't take from the kernel

// Copy the programs from the boot disc into /programs on a drive.
enum FatResult program_copy_all(struct FatVolume* volume);

// Find the program for a name that was typed: a path, or just the name of
// something in this folder or in /programs. False if there isn't one.
bool program_find(const char* name, struct Location* location);

// The location of a program from built_in.h. It has no drive.
void program_find_built_in(const char* name, struct Location* location);

enum Ending {
    ENDED,
    STOPPED,
    CRASHED,
};

// Start a program. The first argument is its name. If it can't start, this says
// why and returns NULL.
struct Task* program_start(const struct Location* location, int argc, char** argv);

// ---- For the shell ----

// Bring a program to the foreground, until it ends or Ctrl+Z is pressed.
void program_wait(struct Task* task);

void program_print_background(const struct Task* task);

// Tell the user about programs in the background that have ended.
void program_report_ended();
bool program_has_ended();

// Is any program of this command line still there?
bool program_is_any_left(); // is there anything to report?

// These are about the programs of this console. Stopping one of another console
// doesn't wait for it.

void program_stop_task(struct Task* task);
void program_stop_all();

// Shell commands. They get the words typed after the name, or NULL.
void command_tasks(char* unused1, char* unused2);
void command_stop(char* number, char* unused);
void command_fg(char* number, char* unused);

// ---- For the program itself ----

// End the current task's program.
__attribute__((noreturn)) void program_exit(int code);
__attribute__((noreturn)) void program_stop();
__attribute__((noreturn)) void program_crashed();

// Give the program more memory. Returns its address, or 0 if there is none.
uint64_t program_grow(uint64_t size);
