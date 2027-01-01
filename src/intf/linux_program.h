#pragma once

#include "cpu_state.h"
#include "linux_screen.h"
#include "location.h"
#include "tasks.h"

#include <stdbool.h>
#include <stdint.h>

// Runs programs that were made for Linux. They are in the same format as ours and
// use the same CPU, but ask the kernel for other things, with "syscall". Everything
// that is special about them is in the files that start with linux_.
//
// See docs/linux.md.

#define LINUX_FILES 128
#define LINUX_LINE_SIZE 256
#define LINUX_TEXT_SIZE 64
#define LINUX_SIGNALS 64

// What an open file number stands for. Several numbers can share one, also in
// different programs: a copy of a program has the same open files.
struct LinuxWatch;

enum LinuxFileKind {
    LINUX_NOTHING,
    LINUX_TERMINAL,
    LINUX_FILE,
    LINUX_FOLDER,
    LINUX_NULL, // the files in /dev
    LINUX_ZERO,
    LINUX_RANDOM,
    LINUX_PIPE,
    LINUX_SOCKET,
    LINUX_TEXT, // a short file that isn't on the disk
    LINUX_WATCH, // a list of files to wait for, see linux_watch.c
};

struct LinuxFile {
    enum LinuxFileKind kind;
    int users; // how many numbers
    int flags; // from opening it
    uint64_t position; // in a folder; files have theirs in the stream
    struct Stream* stream; // of a file, pipe or socket
    struct SharedFile* file; // the one in the stream
    struct Location folder;
    char text[LINUX_TEXT_SIZE];
    struct LinuxWatch* watch;
};

// Settings of the terminal, as Linux programs know them
struct LinuxTerminal {
    uint32_t input_flags;
    uint32_t output_flags;
    uint32_t control_flags;
    uint32_t local_flags;
    uint8_t line;
    uint8_t characters[19];
};

// What programs that were started by each other share
struct LinuxInput {
    int users;
    struct LinuxTerminal terminal;
    char typed[LINUX_LINE_SIZE]; // a line that wasn't read completely yet
    uint32_t typed_start;
    uint32_t typed_end;
    struct LinuxScreen screen;
};

// What to do for a signal, as programs give it
struct LinuxAction {
    uint64_t function; // or 0 for what is normal, 1 to ignore it
    uint64_t flags;
    uint64_t return_address; // where the function returns to
    uint64_t blocked; // signals that have to wait meanwhile
};

struct LinuxProgram {
    struct LinuxFile* numbers[LINUX_FILES]; // NULL if not open
    bool close_on_start[LINUX_FILES]; // when it becomes another program
    struct LinuxInput* input;

    uint64_t memory_end; // of what brk gave
    uint64_t start_time;

    struct LinuxAction actions[LINUX_SIGNALS];
    bool has_old_blocked; // see linux_wait_signal
    uint64_t old_blocked;
    struct CpuState* state; // its registers, during a call
    struct CpuState start_state; // for a copy of another program
};

// A program that is in memory already
struct LinuxImage {
    const uint8_t* file;
    uint64_t base; // where it was put
    uint64_t start;
    uint64_t loader; // where its loader was put, or 0
};

// Make a new task a Linux program. Its memory must be the one in use. Returns what is
// wrong, or NULL.
struct ProgramPlan;
const char* linux_program_init(struct Task* task, const struct LinuxImage* image, const struct ProgramPlan* plan);

// Give a new task what a copy of the current program needs, except its memory. False
// if there is no memory left.
bool linux_program_copy(struct Task* child, const struct Task* parent);

// The program became another one, which keeps the open files.
void linux_program_take(struct LinuxProgram* to, struct LinuxProgram* from);

// Linux has shared libraries and programs in several folders. Here they are all in /lib
// and /programs, on the drive with Folf-OS. False if the path isn't in one of those.
bool linux_find_system(const char* path, struct Location* location);

// Close its files. Does nothing for other programs.
void linux_program_end(struct Task* task);
