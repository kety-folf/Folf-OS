#pragma once

#include "fat.h"
#include "location.h"
#include "streams.h"
#include "tasks.h"

#define MAX_ARGUMENTS 16
#define PROGRAM_KEEP_FREE_PAGES 256 // 1 MB that programs can't take from the kernel

// Copy the programs from the boot disc into /programs on a drive.
enum FatResult program_copy_all(struct FatVolume* volume);

// Find the program for a name that was typed: a path, or just the name of
// something in this folder, in /programs or in /usr/bin. False if there isn't one.
bool program_find(const char* name, struct Location* location);

// The location of a program from built_in.h. It has no drive.
void program_find_built_in(const char* name, struct Location* location);

enum Ending {
    ENDED,
    STOPPED,
    CRASHED,
};

// How a program should start. Everything else can be left empty.
struct ProgramPlan {
    struct Location location;
    int count;
    char** words; // the first one is its name. 16 for our own programs, more for Linux
    char** settings; // for a Linux program, like "HOME=/"
    int settings_count; // or -1 for the normal ones
    struct Stream* input; // instead of the keyboard
    struct Stream* output; // instead of the screen
    struct Task* parent; // the program that starts it
    int group; // to join another one, as in struct Task
    int job;
};

// Start a program. If it can't start, this returns NULL and the problem.
struct Task* program_start(const struct ProgramPlan* plan, const char** problem);

// Get a task for a program that another one starts. NULL if there are too many.
struct Task* program_new_task(struct Task* parent);

enum ProgramResult {
    PROGRAM_FINE,
    PROGRAM_NO_MEMORY,
    PROGRAM_TOO_LONG,
    PROGRAM_IS_NONE, // not a program
    PROGRAM_OTHER_PROBLEM,
};

// Replace the current program with another one, which has the same task. If that worked,
// program_enter() starts it, once everything else is freed.
enum ProgramResult program_replace(const struct ProgramPlan* plan, const char** problem);
__attribute__((noreturn)) void program_enter();

// Get a task for another thread of the current program, then start it. NULL if there are
// too many. Until it starts, it can be given back with tasks_free().
struct Task* program_new_thread();
void program_start_thread(struct Task* thread, void (*run)());

void program_set_name(struct Task* task, const char* name);

// Go through the programs that another one has started, also those that have ended.
// Start with last = NULL. NULL at the end.
struct Task* program_next_child(const struct Task* parent, struct Task* last);

// If the group of the current program gets what is typed, make this the one that
// decides which keys there are. False if it is in the background.
bool program_take_foreground();

// ---- For the shell ----

// Bring a program to the foreground, with those that were started together with it,
// until they end or Ctrl+Z is pressed.
void program_wait(struct Task* task);

// Let everything that was started together with this program go on after Ctrl+Z.
void program_continue(struct Task* task);

void program_print_background(const struct Task* task);

// Tell the user about programs in the background that have ended.
void program_report_ended();
bool program_has_ended();

// Is any program of this command line still there?
bool program_is_any_left(); // is there anything to report?

// Stop a program and its group. This waits for it, unless it is on another console or
// was started by a program.

void program_stop_task(struct Task* task);
void program_stop_all();
void program_stop_detached(); // those that don't belong to any window, when the user leaves. Not services.

// Shell commands. They get the words typed after the name, or NULL.
void command_tasks(char* unused1, char* unused2);
void command_stop(char* number, char* unused);
void command_fg(char* number, char* unused);
void command_bg(char* number, char* unused);

// ---- For the program itself ----

// End only this thread. The program ends with the last one, and with the code of the first.
__attribute__((noreturn)) void program_exit_thread(int code);

// End the current task's program, with all threads.
__attribute__((noreturn)) void program_exit(int code);
__attribute__((noreturn)) void program_stop();
__attribute__((noreturn)) void program_crashed();

// Give the program more memory. Returns its address, or 0 if there is none.
uint64_t program_grow(uint64_t size);
