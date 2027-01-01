#pragma once

#include "location.h"
#include "tasks.h"

#include <stdbool.h>
#include <stdint.h>

// Runs programs that were made for Linux. They are in the same format as ours and
// use the same CPU, but ask the kernel for other things, with "syscall". Everything
// that is special about them is in the files that start with linux_.
//
// For now they can't start other programs. See docs/linux.md.

#define LINUX_FILES 32
#define LINUX_LINE_SIZE 256

// What an open file number stands for. Several numbers can share one.
enum LinuxFileKind {
    LINUX_NOTHING,
    LINUX_TERMINAL,
    LINUX_FILE,
    LINUX_FOLDER,
    LINUX_NULL, // the files in /dev
    LINUX_ZERO,
    LINUX_RANDOM,
};

struct LinuxFile {
    enum LinuxFileKind kind;
    int users; // how many numbers
    int flags; // from opening it
    uint64_t position;
    struct SharedFile* file;
    struct Location folder;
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

struct LinuxProgram {
    struct LinuxFile files[LINUX_FILES];
    struct LinuxFile* numbers[LINUX_FILES]; // NULL if not open
    bool close_on_start[LINUX_FILES]; // only remembered

    uint64_t memory_end; // of what brk gave
    uint64_t ignored_signals; // a bit for each
    uint64_t start_time;

    struct LinuxTerminal terminal;
    char typed[LINUX_LINE_SIZE]; // a line that wasn't read completely yet
    uint32_t typed_start;
    uint32_t typed_end;
    char escape[24]; // the start of a command for the terminal
    uint32_t escape_length;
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
const char* linux_program_init(struct Task* task, const struct LinuxImage* image, int argc, char** argv);

// Linux has shared libraries in several folders. Here they are all in /lib, on the
// drive with Folf-OS. False if the path isn't in one of those folders.
bool linux_find_library(const char* path, struct Location* location);

// Close its files. Does nothing for other programs.
void linux_program_end(struct Task* task);
