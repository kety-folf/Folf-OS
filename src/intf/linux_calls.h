#pragma once

#include "fat.h"
#include "linux_program.h"

#include <stdint.h>

// What Linux programs can ask for, each for the current task. Like on Linux, results
// from -4095 to -1 are problems. Every address must be checked.

enum LinuxProblem {
    LINUX_NOT_PERMITTED = -1,
    LINUX_NOT_FOUND = -2,
    LINUX_INTERRUPTED = -4,
    LINUX_DEVICE_ERROR = -5,
    LINUX_BAD_FILE = -9,
    LINUX_TRY_AGAIN = -11,
    LINUX_NO_MEMORY = -12,
    LINUX_NO_PERMISSION = -13,
    LINUX_BAD_ADDRESS = -14,
    LINUX_BUSY = -16,
    LINUX_EXISTS = -17,
    LINUX_OTHER_DRIVE = -18,
    LINUX_NO_DEVICE = -19,
    LINUX_NOT_A_FOLDER = -20,
    LINUX_IS_A_FOLDER = -21,
    LINUX_BAD_VALUE = -22,
    LINUX_TOO_MANY_FILES = -24,
    LINUX_NOT_A_TERMINAL = -25,
    LINUX_FILE_IN_USE = -26,
    LINUX_FILE_TOO_BIG = -27,
    LINUX_DISK_FULL = -28,
    LINUX_CANT_SEEK = -29,
    LINUX_RESULT_TOO_BIG = -34,
    LINUX_NAME_TOO_LONG = -36,
    LINUX_UNKNOWN_CALL = -38,
    LINUX_NOT_EMPTY = -39,
    LINUX_TIME_IS_UP = -110,
};

// Let others run after this much work
#define LINUX_BYTES_PER_TURN 16384

// The numbers never change; programs contain them.
int64_t linux_run_call(uint64_t number, const uint64_t values[6]);

// ---- linux_files.c ----

#define LINUX_CURRENT_FOLDER -100

int64_t linux_open(int folder, uint64_t path, int flags);
int64_t linux_close(uint64_t number);
int64_t linux_read(uint64_t number, uint64_t address, uint64_t size);
int64_t linux_write(uint64_t number, uint64_t address, uint64_t size);
int64_t linux_read_at(uint64_t number, uint64_t address, uint64_t size, uint64_t position);
int64_t linux_write_at(uint64_t number, uint64_t address, uint64_t size, uint64_t position);
int64_t linux_read_list(uint64_t number, uint64_t list, uint64_t count);
int64_t linux_write_list(uint64_t number, uint64_t list, uint64_t count);
int64_t linux_seek(uint64_t number, int64_t offset, int from);
int64_t linux_cut(uint64_t number, int64_t size);
int64_t linux_cut_path(uint64_t path, int64_t size);
int64_t linux_save(uint64_t number);
int64_t linux_copy_number(uint64_t number, uint64_t lowest, bool close_on_start);
int64_t linux_set_number(uint64_t number, uint64_t wanted, bool close_on_start);
int64_t linux_file_settings(uint64_t number, int command, uint64_t value);
int64_t linux_device_settings(uint64_t number, uint64_t command, uint64_t address);

// Close everything when a program ends.
void linux_close_all(struct LinuxProgram* program);

// For the calls in linux_folders.c. NULL if it isn't open.
struct LinuxFile* linux_get_file(uint64_t number);

// ---- linux_folders.c ----

int64_t linux_problem(enum FatResult result);

// Turn a path into a location. A folder number says where it starts, if it isn't a
// whole path.
int64_t linux_find_path(int folder, uint64_t path, struct Location* location);

int64_t linux_get_info(int folder, uint64_t path, uint64_t address, int flags);
int64_t linux_get_open_info(uint64_t number, uint64_t address);
int64_t linux_check_access(int folder, uint64_t path, int access);

// Files have no permissions of their own, and there are no links. So these only
// check the path, and give the answer that fits.
int64_t linux_set_access(int folder, uint64_t path);
int64_t linux_read_link(int folder, uint64_t path);

int64_t linux_list_folder(uint64_t number, uint64_t address, uint64_t size);
int64_t linux_make_folder(int folder, uint64_t path);
int64_t linux_remove(int folder, uint64_t path, bool is_folder);
int64_t linux_rename(int old_folder, uint64_t old_path, int new_folder, uint64_t new_path, uint32_t flags);
int64_t linux_get_folder(uint64_t address, uint64_t size);
int64_t linux_change_folder(uint64_t path);
int64_t linux_change_open_folder(uint64_t number);

// ---- linux_memory.c ----

int64_t linux_set_memory_end(uint64_t address);
int64_t linux_map(uint64_t address, uint64_t size, int access, int flags, uint64_t number, uint64_t position);
int64_t linux_unmap(uint64_t address, uint64_t size);
int64_t linux_protect(uint64_t address, uint64_t size, int access);
int64_t linux_check_memory(uint64_t address, uint64_t size, uint64_t answer);

// ---- linux_terminal.c ----

void linux_terminal_init(struct LinuxTerminal* terminal);
int64_t linux_terminal_read(uint8_t* data, uint64_t size);
int64_t linux_terminal_write(const uint8_t* data, uint64_t size);
int64_t linux_terminal_settings(uint64_t command, uint64_t address);

// True if something was typed that the program hasn't read.
bool linux_terminal_has_keys();

// ---- linux_wait.c ----

// Wait until one of the files is ready, for this many ms. Below 0 is forever.
int64_t linux_wait(uint64_t address, uint64_t count, int64_t wait);
int64_t linux_wait_time(uint64_t address, uint64_t count, uint64_t time_address);

// Wait while a number in memory has this value, until another thread says that it
// changed. There are no threads yet, so that never happens.
int64_t linux_wait_number(uint64_t address, int command, uint32_t value, uint64_t time_address);

// ---- linux_info.c ----

int64_t linux_get_time(int clock, uint64_t address);
int64_t linux_get_time_of_day(uint64_t address);
int64_t linux_get_seconds(uint64_t address);
int64_t linux_sleep(int clock, int flags, uint64_t address);
int64_t linux_get_names(uint64_t address);
int64_t linux_get_limit(int which, uint64_t address);
int64_t linux_get_usage(uint64_t address);
int64_t linux_get_times(uint64_t address);
int64_t linux_get_random(uint64_t address, uint64_t size);
int64_t linux_set_thread(uint64_t command, uint64_t address);
int64_t linux_set_signal(uint64_t signal, uint64_t action, uint64_t old, uint64_t size);
int64_t linux_send_signal(uint64_t task, uint64_t signal);
int64_t linux_get_user();
int64_t linux_get_priority(uint64_t address);
