#pragma once

#include "fat.h"
#include "linux_program.h"
#include "sockets.h"

#include <stdbool.h>
#include <stdint.h>

// What Linux programs can ask for, each for the current task. Like on Linux, results
// from -4095 to -1 are problems. Every address must be checked.

enum LinuxProblem {
    LINUX_NOT_PERMITTED = -1,
    LINUX_NOT_FOUND = -2,
    LINUX_NO_PROGRAM = -3,
    LINUX_INTERRUPTED = -4,
    LINUX_DEVICE_ERROR = -5,
    LINUX_NO_ADDRESS = -6, // nothing is there, such as no terminal
    LINUX_TOO_LONG = -7,
    LINUX_NOT_A_PROGRAM = -8,
    LINUX_BAD_FILE = -9,
    LINUX_NO_CHILD = -10,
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
    LINUX_NO_READER = -32,
    LINUX_OUT_OF_RANGE = -33,
    LINUX_RESULT_TOO_BIG = -34,
    LINUX_DEADLOCK = -35,
    LINUX_NAME_TOO_LONG = -36,
    LINUX_NO_LOCKS = -37,
    LINUX_UNKNOWN_CALL = -38,
    LINUX_NOT_EMPTY = -39,
    LINUX_LOOP = -40,
    LINUX_NUMBER_TOO_BIG = -75,
    LINUX_NOT_A_SOCKET = -88,
    LINUX_NO_RECEIVER = -89,
    LINUX_TOO_LONG_MESSAGE = -90,
    LINUX_OTHER_TYPE = -91,
    LINUX_NO_SUCH_SETTING = -92,
    LINUX_NO_PROTOCOL = -93,
    LINUX_NO_SUCH_TYPE = -94,
    LINUX_NOT_SUPPORTED = -95,
    LINUX_NO_FAMILY = -97,
    LINUX_WRONG_FAMILY = -97,
    LINUX_NAME_TAKEN = -98,
    LINUX_NOT_OUR_ADDRESS = -99,
    LINUX_NO_NETWORK = -101,
    LINUX_CUT = -104,
    LINUX_IS_CONNECTED = -106,
    LINUX_NOT_CONNECTED = -107,
    LINUX_TOO_MANY_INSIDE = -109, // files in files that are on their way
    LINUX_TIME_IS_UP = -110,
    LINUX_REFUSED = -111,
    LINUX_UNREACHABLE = -113,
    LINUX_IS_CONNECTING = -114,
    LINUX_STARTED = -115,
};

#define LINUX_VERSION "5.15.0" // the one that we are most like

// Let others run after this much work
#define LINUX_BYTES_PER_TURN 16384

// The numbers never change; programs contain them.
int64_t linux_run_call(uint64_t number, const uint64_t values[6]);

// ---- linux_files.c ----

#define LINUX_CURRENT_FOLDER -100
#define NEW_FILE_LIMITS 022 // unless a program changes that

int64_t linux_open(int folder, uint64_t path, int flags, uint32_t mode); // mode is only for a new one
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

int64_t linux_make_pipe(uint64_t address, int flags);
int64_t linux_make_memory_file(uint64_t name, int flags);

// Get a number for a socket, or close it if that doesn't work.
int64_t linux_add_socket(struct Socket* socket, int flags);
int64_t linux_add_stream(enum LinuxFileKind kind, struct Stream* stream, int flags);

// Get a number for something else. data belongs to the kind, and stays the caller's if it fails.
int64_t linux_add_file(enum LinuxFileKind kind, void* data, int flags);

// Send a file to another program: keep it, and there give it a number, or release it.
void linux_keep_file(struct LinuxFile* file);
int64_t linux_release_file(struct LinuxFile* file);
int64_t linux_give_number(struct LinuxFile* file, bool close_on_start);

// Something happened to an open folder, see fat.h.
void linux_tell_folder(const struct LinuxFile* file, enum FatChange change);

// Close all of these, or only when another program starts.
int64_t linux_close_range(uint32_t first, uint32_t last, int flags);

// Turn a result from streams.h or sockets.h into one for Linux programs. Writing when
// nobody reads can end the program with a signal.
int64_t linux_stream_result(int64_t result, bool has_signal);

bool linux_can_read(const struct LinuxFile* file);
bool linux_can_write(const struct LinuxFile* file);

// The first three numbers of a program that was started by our own command line. False
// if there is no memory left.
bool linux_open_first(struct LinuxProgram* program, const struct Task* task);

// Close everything when a program ends, or only what the next one shouldn't get.
void linux_close_all(struct LinuxProgram* program);
void linux_close_on_start(struct LinuxProgram* program);

// Find an open file. NULL if it isn't open. Other threads can close it while this call
// waits, but it stays until linux_release_files(), at the end of the call.
struct LinuxFile* linux_get_file(uint64_t number);
void linux_release_files(struct LinuxThread* thread);

// The same, but only until this call waits. For calls that ask again after that.
struct LinuxFile* linux_look_at_file(uint64_t number);

// ---- linux_locks.c ----

int64_t linux_lock_part(uint64_t number, int command, uint64_t address);
int64_t linux_lock_file(uint64_t number, int how);

// Nobody has this open any more.
void linux_forget_locks(const struct LinuxFile* file);

// The program closed one of its numbers for this file.
void linux_forget_program_locks(const struct LinuxProgram* program, const struct LinuxFile* file);

// The program became another one.
void linux_move_locks(const struct LinuxProgram* to, const struct LinuxProgram* from);

// ---- linux_sockets.c ----

int64_t linux_make_socket(int family, int type, int protocol);
int64_t linux_make_socket_pair(int family, int type, int protocol, uint64_t address);
int64_t linux_name_socket(uint64_t number, uint64_t address, uint64_t size);
int64_t linux_listen(uint64_t number, int room);
int64_t linux_accept(uint64_t number, uint64_t address, uint64_t size_address, int flags);
int64_t linux_connect(uint64_t number, uint64_t address, uint64_t size);
int64_t linux_end_socket(uint64_t number, int how);
int64_t linux_get_socket_address(uint64_t number, uint64_t address, uint64_t size_address, bool is_theirs);
int64_t linux_send(uint64_t number, uint64_t data, uint64_t size, int flags, uint64_t address, uint64_t address_size);
int64_t linux_receive(uint64_t number, uint64_t data, uint64_t size, int flags, uint64_t address, uint64_t size_address);
int64_t linux_send_message(uint64_t number, uint64_t address, int flags);
int64_t linux_send_messages(uint64_t number, uint64_t address, uint64_t count, int flags);
int64_t linux_receive_message(uint64_t number, uint64_t address, int flags);

// Lists that files are read and written with must be one message for some sockets.
bool linux_list_is_message(uint64_t number);
int64_t linux_use_list_message(uint64_t number, uint64_t list, uint64_t count, bool is_writing);
int64_t linux_set_socket(uint64_t number, int level, int setting, uint64_t address, uint64_t size);
int64_t linux_get_socket(uint64_t number, int level, int setting, uint64_t address, uint64_t size_address);

// The name of a local socket, from a path. False if it is too long.
bool linux_find_socket_name(const char* text, struct SocketAddress* address);

// ---- linux_folders.c ----

int64_t linux_problem(enum FatResult result);

// Turn a path into a location. A folder number says where it starts, if it isn't a
// whole path.
int64_t linux_find_path(int folder, uint64_t path, struct Location* location);
bool linux_has_slash(uint64_t path); // at the end, so it must be a folder
int64_t linux_find_name(int folder, uint64_t path, struct Location* location); // if it is a link, don't follow it

int64_t linux_find_entry(const struct Location* location, struct FatEntry* entry); // if the user may see it
int64_t linux_get_info(int folder, uint64_t path, uint64_t address, int flags);
int64_t linux_get_open_info(uint64_t number, uint64_t address);
int64_t linux_check_access(int folder, uint64_t path, int access);

// What these set, only ext4 and Btrfs can store. FAT just knows if a file can be changed.
int64_t linux_set_access(int folder, uint64_t path, uint32_t mode, int flags);
int64_t linux_set_open_access(uint64_t number, uint32_t mode);
int64_t linux_set_owner(int folder, uint64_t path, uint32_t user, uint32_t group, int flags);
int64_t linux_set_open_owner(uint64_t number, uint32_t user, uint32_t group);
int64_t linux_make_link(uint64_t target, int folder, uint64_t path);
int64_t linux_read_link(int folder, uint64_t path, uint64_t address, uint64_t size);

// Add something to the list of what is in a folder. False if there is no more room.
bool linux_add_item(uint64_t address, uint64_t size, uint64_t* used, uint64_t number, uint64_t next, int type, const char* name);
int64_t linux_give_proc_info(uint64_t address, uint32_t mode, uint64_t number);

// Change the date of a file, or of an open one if there is no path. times can be 0 for now.
int64_t linux_set_times(int folder, uint64_t path, uint64_t times, int flags);

int64_t linux_list_folder(uint64_t number, uint64_t address, uint64_t size);
int64_t linux_make_folder(int folder, uint64_t path, uint32_t mode);
int64_t linux_remove(int folder, uint64_t path, bool is_folder);
// A second name for a file. FAT can't do that, except for shared memory, where the C library
// gives a new one its real name like this. Then it only gets another name.
int64_t linux_add_name(int old_folder, uint64_t old_path, int new_folder, uint64_t new_path, int flags);

// The place for something in /dev/shm.
bool linux_find_shared_name(const char* path, struct Location* location);

int64_t linux_rename(int old_folder, uint64_t old_path, int new_folder, uint64_t new_path, uint32_t flags);
int64_t linux_get_folder(uint64_t address, uint64_t size);
int64_t linux_change_folder(uint64_t path);
int64_t linux_change_open_folder(uint64_t number);

// ---- linux_memory.c ----

int64_t linux_set_memory_end(uint64_t address);
int64_t linux_map(uint64_t address, uint64_t size, int access, int flags, uint64_t number, uint64_t position);
int64_t linux_unmap(uint64_t address, uint64_t size);
int64_t linux_protect(uint64_t address, uint64_t size, int access);
int64_t linux_advise_memory(uint64_t address, uint64_t size, int advice);
int64_t linux_check_memory(uint64_t address, uint64_t size, uint64_t answer);
int64_t linux_save_memory(uint64_t address, uint64_t size, int flags);

// Give the program all of this, at any address if it is 0. access is as for linux_map.
struct SharedMemory;
int64_t linux_map_shared(struct SharedMemory* memory, uint64_t address, uint64_t size, int access, bool is_protected);

// ---- linux_segments.c ----

int64_t linux_find_segment(int32_t key, uint64_t size, int flags);
int64_t linux_use_segment(int32_t number, uint64_t address, int flags);
int64_t linux_leave_segment(uint64_t address);
int64_t linux_change_segment(int32_t number, int command, uint64_t address);

// ---- linux_terminal.c ----

#define LINUX_TERMINAL_NUMBER 0x8800 // of the device, plus the number of the console

void linux_terminal_init(struct LinuxTerminal* terminal);
// These are for open files that are a window. It may be gone.
bool linux_terminal_exists(const struct LinuxFile* file);
int64_t linux_terminal_read(const struct LinuxFile* file, uint8_t* data, uint64_t size);
int64_t linux_terminal_write(const struct LinuxFile* file, const uint8_t* data, uint64_t size);
int64_t linux_terminal_settings(const struct LinuxFile* file, uint64_t command, uint64_t address);
void linux_release_input(struct LinuxInput* input);

// True if something was typed that the program hasn't read.
bool linux_terminal_has_keys(const struct LinuxFile* file);
bool linux_terminal_uses_window(const struct Task* task); // all of it, like an editor does
uint64_t linux_terminal_news(const struct LinuxFile* file); // changes with every key

// ---- linux_watch.c ----

// Lists of files to wait for (epoll). Waiting is as in linux_wait.
int64_t linux_make_watch(int flags);
int64_t linux_change_watch(uint64_t list_number, int command, uint64_t number, uint64_t address);
int64_t linux_wait_watch(uint64_t number, uint64_t address, int count, int64_t wait);

void linux_close_watch(struct LinuxWatch* watch);
bool linux_watch_is_ready(const struct LinuxWatch* watch);
void linux_forget_watched(const struct LinuxFile* file); // it is closed now

// ---- linux_events.c ----

int64_t linux_make_counter(uint32_t count, int flags);
int64_t linux_make_timer(int clock, int flags);
int64_t linux_change_timer(uint64_t number, int flags, uint64_t address, uint64_t old);
int64_t linux_read_timer(uint64_t number, uint64_t address);
int64_t linux_make_signal_file(int number, uint64_t address, uint64_t size, int flags); // -1 for a new one

// Signals that wait because they are blocked. Taking one returns 0 if there is none of those.
uint64_t linux_waiting_signals();
int linux_take_signal(uint64_t wanted);

// For all files that only tell what happened
bool linux_is_event(const struct LinuxFile* file);
int64_t linux_use_event(struct LinuxFile* file, uint64_t address, uint64_t size, bool is_writing);
int16_t linux_event_ready(const struct LinuxFile* file);
uint64_t linux_event_news(const struct LinuxFile* file, int16_t wanted); // changes with everything new
void linux_close_event(struct LinuxFile* file);

// ---- linux_changes.c ----

int64_t linux_make_changes(int flags);
int64_t linux_watch_path(uint64_t number, uint64_t path, uint32_t wanted);
int64_t linux_unwatch(uint64_t number, int watch_number);

int64_t linux_read_changes(struct LinuxChanges* list, uint64_t address, uint64_t size);
bool linux_has_changes(const struct LinuxChanges* list);
uint64_t linux_changes_news(const struct LinuxChanges* list);
uint32_t linux_changes_size(const struct LinuxChanges* list);
void linux_end_changes(struct LinuxChanges* list);

// ---- linux_proc.c ----

enum LinuxProcKind {
    PROC_NOTHING,
    PROC_FOLDER,
    PROC_FILE,
    PROC_LINK,
};

// Is this path in /proc? Then get its name there. Everything else wants that name.
bool linux_proc_find(int folder, uint64_t path, bool follows, char name[LINUX_TEXT_SIZE]);
enum LinuxProcKind linux_proc_kind(const char* name);

int64_t linux_proc_get_info(const char* name, uint64_t address);
int64_t linux_proc_read_link(const char* name, uint64_t address, uint64_t size);

// What a link leads to: an open file of this program, or a location. If it is neither, the
// drive of the location stays as it was.
struct LinuxFile* linux_proc_follow(const char* name, struct Location* location);

int64_t linux_proc_fill(struct LinuxFile* file); // make its text again
int64_t linux_proc_list(struct LinuxFile* file, uint64_t address, uint64_t size);

// ---- linux_wait.c ----

// Can it ever make a program wait? And what of this can be done now without waiting?
bool linux_can_wait(const struct LinuxFile* file);
int16_t linux_get_ready(const struct LinuxFile* file, int16_t wanted);

// Read a length of time in ms. 0, or what is wrong.
int64_t linux_read_wait(uint64_t address, int64_t* wait);

// Wait until one of the files is ready, for this many ms. Below 0 is forever.
int64_t linux_wait(uint64_t address, uint64_t count, int64_t wait);
int64_t linux_wait_time(uint64_t address, uint64_t count, uint64_t time_address);

// The same, with a bit for each number: those to read, write, or that have something
// urgent. In the older call, the time is in millionths and is replaced by what is left.
int64_t linux_select(int count, const uint64_t sets[3], uint64_t time_address, bool is_old);

// ---- linux_terminals.c ----

// Open a file in /dev that is a terminal. stream stays NULL for the window.
struct Stream;
int64_t linux_open_terminal(const char* name, int flags, struct Stream** stream);
int linux_terminal_number(const char* name); // from /dev/pts/12, or -1
int64_t linux_made_terminal_settings(struct Stream* stream, uint64_t command, uint64_t address);

// The program with this number ends, or wants no terminal any more.
void linux_terminal_leave(struct LinuxProgram* leaving, int number);
int64_t linux_get_session(int64_t number);

// ---- linux_threads.c ----

int64_t linux_start_thread(uint64_t flags, uint64_t stack, uint64_t parent_number, uint64_t own_number, uint64_t pointer);
__attribute__((noreturn)) void linux_exit_thread(int code);
int64_t linux_set_number_address(uint64_t address); // returns the number of the thread
int64_t linux_get_processors(int64_t number, uint64_t size, uint64_t address);

// Wait while a number in memory has this value, until another thread says that it
// changed. Or be that other thread. time is an address, or how many to move.
int64_t linux_use_number(uint64_t address, int command, uint32_t value, uint64_t time, uint64_t other_address, uint32_t last);

// ---- linux_signals.c ----

#define SIGNAL_BAD_ADDRESS 11
#define SIGNAL_WAIT_FOR_KEYS 21 // for a program in the background that wants to read

int64_t linux_set_signal(uint64_t signal, uint64_t address, uint64_t old, uint64_t size);
int64_t linux_block_signals(int how, uint64_t address, uint64_t old, uint64_t size);
int64_t linux_wait_signal(uint64_t address, uint64_t size); // 0 to keep the blocked ones

// Which ones wait, or wait for one of these and take it. 0 for the time is forever.
int64_t linux_get_waiting_signals(uint64_t address, uint64_t size);
int64_t linux_wait_for_signals(uint64_t address, uint64_t info, uint64_t time, uint64_t size);

// For calls that block other signals only while they wait. 0 to change nothing.
int64_t linux_block_for_call(uint64_t address, uint64_t size);
int64_t linux_unblock_after_call(int64_t result); // returns the result

// Get a signal after some time.
int64_t linux_set_alarm(uint32_t seconds);
int64_t linux_set_timer(int which, uint64_t address, uint64_t old);
int64_t linux_get_timer(int which, uint64_t address);

// To a program, or a group if it is below 0, or its own group if it is 0.
int64_t linux_send_signal(int64_t number, uint64_t signal);

// To one thread. Its program must be this one, unless that is -1.
int64_t linux_send_thread_signal(int64_t program_number, int64_t number, uint64_t signal);

// If a signal is waiting, make the program run its function for it. call is the one that
// it just did, or -1 if it was calculating. The program may end here.
void linux_run_signals(struct CpuState* state, int64_t call);
int64_t linux_end_signal(struct CpuState* state);

// Another stack for the functions of signals, such as for when the normal one is full
int64_t linux_set_signal_stack(const struct CpuState* state, uint64_t address, uint64_t old);

// The program did something that the CPU doesn't allow. False if it has no function for that.
bool linux_catch_problem(struct CpuState* state, int signal, int reason, uint64_t address);

// ---- linux_start.c ----

int64_t linux_fork(uint64_t flags, uint64_t stack, uint64_t parent_number, uint64_t child_number, uint64_t pointer);
void linux_run_copy(); // where a new task starts, with the registers from start_state
int64_t linux_replace(uint64_t path, uint64_t arguments, uint64_t settings);
int64_t linux_wait_any_child(int kind, int64_t which, uint64_t address, int options, uint64_t usage); // waitid
int64_t linux_wait_child(int64_t which, uint64_t address, int options, uint64_t usage);

int64_t linux_get_group(int64_t number);
int64_t linux_set_group(int64_t number, int64_t group);
int64_t linux_leave_group();
int64_t linux_set_foreground(int32_t group);

// ---- linux_info.c ----

int64_t linux_get_time(int clock, uint64_t address);
// How many ms to wait, from a length of time, or until a time of a clock. Returns what is
// wrong, or 0.
int64_t linux_read_timeout(int clock, bool is_until, uint64_t address, uint64_t* wait);
int64_t linux_get_clock_step(int clock, uint64_t address);
int64_t linux_get_time_of_day(uint64_t address);
int64_t linux_get_seconds(uint64_t address);
// If a signal ends it early, the last one gets how much is left.
int64_t linux_sleep(int clock, int flags, uint64_t address, uint64_t rest);
int64_t linux_get_names(uint64_t address);
int64_t linux_get_limit(int which, uint64_t address);
int64_t linux_get_usage(uint64_t address);
int64_t linux_get_system(uint64_t address);
int64_t linux_get_times(uint64_t address);
int64_t linux_get_random(uint64_t address, uint64_t size);
int64_t linux_set_thread(uint64_t command, uint64_t address);
int64_t linux_get_user();

// A program can't become someone else, but many make sure that they are who they are. Users
// and groups are the same here, and UINT32_MAX is no change.
int64_t linux_set_users(uint32_t real, uint32_t used, uint32_t saved);
int64_t linux_get_users(uint64_t real_address, uint64_t used_address, uint64_t saved_address);
int64_t linux_get_groups(int room, uint64_t address);
int64_t linux_set_groups(uint64_t count, uint64_t address);
int64_t linux_get_priority(uint64_t address);
