#include "linux_calls.h"
#include "built_in.h"
#include "console.h"
#include "memory.h"
#include "net.h"
#include "open_files.h"
#include "permissions.h"
#include "random.h"
#include "shared_files.h"
#include "sockets.h"
#include "streams.h"
#include "string.h"
#include "user_memory.h"

#define FLAG_ACCESS 03 // these two bits: read, write or both
#define FLAG_READ_ONLY 0
#define FLAG_WRITE_ONLY 1
#define FLAG_BOTH 2
#define FLAG_CREATE 0100
#define FLAG_NEW 0200 // it must not exist yet
#define FLAG_EMPTY 01000
#define FLAG_APPEND 02000
#define FLAG_FOLDER 0200000
#define FLAG_CLOSE_ON_START 02000000
#define FLAG_DONT_WAIT 04000 // only for pipes and sockets
#define FLAGS_THAT_CHANGE (FLAG_APPEND | FLAG_DONT_WAIT)

#define MAX_LIST 1024

static struct LinuxProgram* program() {
    return tasks_current()->linux_program;
}

struct LinuxFile* linux_look_at_file(uint64_t number) {
    return number < LINUX_FILES ? program()->numbers[number] : NULL;
}

struct LinuxFile* linux_get_file(uint64_t number) {
    struct LinuxFile* file = linux_look_at_file(number);

    if (file == NULL || tasks_program(tasks_current())->num_threads == 0) {
        return file; // nobody else can close it
    }
    struct LinuxFile** used = tasks_current()->linux_thread->used;
    for (int i = 0; i < LINUX_USED_FILES; i++) {
        if (used[i] == NULL) {
            used[i] = file;
            file->users++;
        }
        if (used[i] == file) {
            return file;
        }
    }
    return NULL; // no call uses that many
}

bool linux_can_read(const struct LinuxFile* file) {
    return (file->flags & FLAG_ACCESS) != FLAG_WRITE_ONLY;
}

bool linux_can_write(const struct LinuxFile* file) {
    return (file->flags & FLAG_ACCESS) != FLAG_READ_ONLY;
}

// Something that comes from another program or computer, so it has no positions
static bool is_flow(const struct LinuxFile* file) {
    return file->kind == LINUX_PIPE || file->kind == LINUX_SOCKET;
}

// ---- Opening and closing ----

static int find_number(uint64_t lowest) {
    for (uint64_t i = lowest; i < LINUX_FILES; i++) {
        if (program()->numbers[i] == NULL) {
            return i;
        }
    }

    return LINUX_TOO_MANY_FILES;
}

static bool is_terminal(const char* name) {
    static const char start[] = "/dev/pts/";

    return strcmp(name, "/dev/tty") == 0 || (memcmp(name, start, sizeof(start) - 1) == 0
        && name[sizeof(start) - 1] == '0' + console_number(console_current()) && name[sizeof(start)] == '\0');
}

static enum LinuxFileKind find_device(const char* name) {
    return strcmp(name, "/dev/null") == 0 ? LINUX_NULL
        : strcmp(name, "/dev/zero") == 0 ? LINUX_ZERO
        : is_terminal(name) ? LINUX_TERMINAL
        : strcmp(name, "/dev/random") == 0 || strcmp(name, "/dev/urandom") == 0 ? LINUX_RANDOM
        : LINUX_NOTHING;
}

// Open what is at a location, which may have to be made first.
static int64_t open_location(struct LinuxFile* file, const struct Location* location) {
    struct FatVolume* volume = &location->drive->volume;
    struct FatEntry entry;
    bool is_writing = linux_can_write(file) || (file->flags & FLAG_EMPTY);
    bool is_new = false;
    enum FatResult result = permissions_check(location, ACCESS_READ);

    if (result == FAT_OK) {
        result = fat_find(volume, location->path, &entry);
    }
    if (result == FAT_NOT_FOUND && (file->flags & FLAG_CREATE)) {
        result = permissions_check(location, ACCESS_WRITE);
        if (result == FAT_OK) {
            result = fat_write_whole(volume, location->path, NULL, 0);
            is_new = true;
        }
        if (result == FAT_OK) {
            result = fat_find(volume, location->path, &entry);
        }
    } else if (result == FAT_OK && (file->flags & FLAG_CREATE) && (file->flags & FLAG_NEW)) {
        result = FAT_EXISTS;
    }
    if (result != FAT_OK) {
        return linux_problem(result);
    }

    if (entry.is_folder) {
        if (is_writing || (file->flags & FLAG_CREATE)) {
            return LINUX_IS_A_FOLDER;
        }
        file->kind = LINUX_FOLDER;
        file->folder = *location;
        fat_tell(volume, &entry, FAT_WAS_OPENED);
        return 0;
    }
    if (file->flags & FLAG_FOLDER) {
        return LINUX_NOT_A_FOLDER;
    }

    if (is_writing) {
        result = entry.is_read_only ? FAT_READ_ONLY : permissions_check(location, ACCESS_WRITE);
        if (result != FAT_OK) {
            return linux_problem(result);
        }
        // our own programs don't expect files to change while they read them
        if (open_files_is_read(location, &entry)) {
            return LINUX_FILE_IN_USE;
        }
    }

    file->file = shared_file_open(location, &result);
    if (file->file == NULL) {
        return result == FAT_OK ? LINUX_NO_MEMORY : linux_problem(result);
    }
    if (file->flags & FLAG_EMPTY) {
        result = shared_file_cut(file->file, 0);
        if (!is_new) {
            fat_tell(volume, shared_file_entry(file->file), FAT_WAS_WRITTEN);
        }
    }
    file->stream = result == FAT_OK ? stream_make_file(file->file) : NULL;
    if (file->stream == NULL) {
        shared_file_close(file->file);
        return result == FAT_OK ? LINUX_NO_MEMORY : linux_problem(result);
    }
    file->kind = LINUX_FILE;
    file->folder = *location;
    file->stream->is_adding = file->flags & FLAG_APPEND;
    file->stream->is_writer = linux_can_write(file);
    stream_tell(file->stream, FAT_WAS_OPENED);
    return 0;
}

// Let a number stand for a file.
static void set_number(int number, struct LinuxFile* file) {
    program()->numbers[number] = file;
    program()->close_on_start[number] = file->flags & FLAG_CLOSE_ON_START;
}

static struct LinuxFile* make_file(enum LinuxFileKind kind, int flags) {
    struct LinuxFile* file = memory_alloc(sizeof(*file));

    if (file != NULL) {
        file->kind = kind;
        file->flags = flags;
        file->users = 1;
    }
    return file;
}

static void write_address(uint32_t address, char* text) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        uint32_t part = address >> shift & 0xFF;

        if (part >= 100) {
            *text++ = '0' + part / 100;
        }
        if (part >= 10) {
            *text++ = '0' + part / 10 % 10;
        }
        *text++ = '0' + part % 10;
        *text++ = shift > 0 ? '.' : '\n';
    }
    *text = '\0';
}

// Where programs look for the certificates to trust. Each Linux has its own place.
static bool is_certificate_list(const char* name) {
    return strcmp(name, "/etc/ssl/certs/ca-certificates.crt") == 0 || strcmp(name, "/usr/lib/ssl/cert.pem") == 0
        || strcmp(name, "/etc/ssl/cert.pem") == 0 || strcmp(name, "/etc/pki/tls/certs/ca-bundle.crt") == 0;
}

// Linux programs look in two files to find other computers by name, and in another one for
// certificates. If the user hasn't made those, they get what Folf-OS has itself.
static bool make_text(const char* name, struct LinuxFile* file) {
    static const char hosts[] = "127.0.0.1 localhost\n";
    static const char server[] = "nameserver ";
    char* text = file->text;

    file->data = (const uint8_t*) text;
    if (is_certificate_list(name)) {
        file->data = built_in_certificates(&file->size);
        return true;
    }

    if (strcmp(name, "/etc/hosts") == 0) {
        memcpy(text, hosts, sizeof(hosts));
        file->size = sizeof(hosts) - 1;
        return true;
    }
    if (strcmp(name, "/etc/resolv.conf") != 0) {
        return false;
    }
    socket_prepare(); // or we don't know it yet
    if (net_settings.name_server == 0) {
        return false;
    }
    memcpy(text, server, sizeof(server));
    write_address(net_settings.name_server, text + sizeof(server) - 1);
    file->size = strlen(text);
    return true;
}

void linux_tell_folder(const struct LinuxFile* file, enum FatChange change) {
    struct FatEntry entry;

    if (fat_has_listener() && linux_find_entry(&file->folder, &entry) == 0 && entry.is_folder) {
        fat_tell(&file->folder.drive->volume, &entry, change);
    }
}

static int64_t release(struct LinuxFile* file) {
    if (--file->users > 0) {
        return 0;
    }
    linux_forget_watched(file);
    if (file->kind == LINUX_WATCH) {
        linux_close_watch(file->watch);
    } else if (linux_is_event(file)) {
        linux_close_event(file);
    } else if (file->kind == LINUX_FOLDER) {
        linux_tell_folder(file, FAT_READER_CLOSED);
    }
    enum FatResult result = stream_release(file->stream);
    memory_free(file->made);
    memory_free(file);
    return linux_problem(result);
}

// Open something in /proc that isn't on a disk. If that is an open file, it gets one more
// number.
static int64_t open_proc(const char* name, int flags, struct LinuxFile* same) {
    enum LinuxProcKind kind = linux_proc_kind(name);
    struct LinuxFile* file = same;
    int number = find_number(0);

    if (same == NULL) {
        if (kind != PROC_FOLDER && kind != PROC_FILE) {
            return LINUX_NOT_FOUND;
        }
        if ((flags & FLAG_ACCESS) != FLAG_READ_ONLY) {
            return kind == PROC_FOLDER ? LINUX_IS_A_FOLDER : LINUX_NO_PERMISSION;
        }
        if (kind == PROC_FILE && (flags & FLAG_FOLDER)) {
            return LINUX_NOT_A_FOLDER;
        }
        file = make_file(kind == PROC_FOLDER ? LINUX_PROC_FOLDER : LINUX_TEXT, flags);
        if (file == NULL) {
            return LINUX_NO_MEMORY;
        }
        memcpy(file->text, name, LINUX_TEXT_SIZE);
        file->is_proc = true;
    } else {
        file->users++;
    }
    program()->numbers[number] = file;
    program()->close_on_start[number] = flags & FLAG_CLOSE_ON_START;
    return number;
}

int64_t linux_open(int folder, uint64_t path, int flags) {
    struct Location location = { 0 };
    char start[48]; // enough for all special names
    char name[LINUX_TEXT_SIZE];

    if (find_number(0) < 0) {
        return LINUX_TOO_MANY_FILES;
    }

    if (linux_proc_find(folder, path, true, name)) {
        struct LinuxFile* same = linux_proc_follow(name, &location);

        if (same != NULL || location.drive == NULL) {
            return open_proc(name, flags, same);
        }
    }

    enum LinuxFileKind device = user_memory_copy_text(path, start, sizeof(start)) ? find_device(start) : LINUX_NOTHING;
    struct LinuxFile* file = make_file(device, flags);
    if (file == NULL) {
        return LINUX_NO_MEMORY;
    }
    if (device == LINUX_NOTHING) {
        int64_t result = linux_find_path(folder, path, &location);
        if (result == 0) {
            result = open_location(file, &location);
        }
        if (result == LINUX_NOT_FOUND && !linux_can_write(file) && user_memory_copy_text(path, start, sizeof(start)) && make_text(start, file)) {
            file->kind = LINUX_TEXT;
            result = 0;
        }
        if (result < 0) {
            memory_free(file);
            return result;
        }
    }

    // another thread may have taken the one that was free
    int number = find_number(0);
    if (number < 0) {
        release(file);
        return number;
    }
    set_number(number, file);
    return number;
}

int64_t linux_add_file(enum LinuxFileKind kind, void* data, int flags) {
    int number = find_number(0);
    struct LinuxFile* file = number < 0 ? NULL : make_file(kind, flags);

    if (file == NULL) {
        return number < 0 ? number : LINUX_NO_MEMORY;
    }
    if (kind == LINUX_WATCH) {
        file->watch = data;
    } else if (kind == LINUX_CHANGES) {
        file->changes = data;
    } else {
        file->event = data;
    }
    set_number(number, file);
    return number;
}

int64_t linux_make_pipe(uint64_t address, int flags) {
    int32_t numbers[2] = { find_number(0) };
    struct Stream* streams[2];

    if (flags & ~(FLAG_CLOSE_ON_START | FLAG_DONT_WAIT)) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, sizeof(numbers), true)) {
        return LINUX_BAD_ADDRESS;
    }
    numbers[1] = numbers[0] < 0 ? numbers[0] : find_number(numbers[0] + 1);
    if (numbers[1] < 0) {
        return LINUX_TOO_MANY_FILES;
    }

    struct LinuxFile* reader = make_file(LINUX_PIPE, flags | FLAG_READ_ONLY);
    struct LinuxFile* writer = make_file(LINUX_PIPE, flags | FLAG_WRITE_ONLY);
    if (reader == NULL || writer == NULL || !stream_make_pipe(&streams[0], &streams[1])) {
        memory_free(reader);
        memory_free(writer);
        return LINUX_NO_MEMORY;
    }
    reader->stream = streams[0];
    writer->stream = streams[1];
    set_number(numbers[0], reader);
    set_number(numbers[1], writer);
    memcpy((void*) address, numbers, sizeof(numbers));
    return 0;
}

int64_t linux_add_socket(struct Socket* socket, int flags) {
    int number = find_number(0);
    struct LinuxFile* file = number < 0 ? NULL : make_file(LINUX_SOCKET, flags);

    if (file != NULL) {
        file->stream = stream_make_socket(socket);
    }
    if (file == NULL || file->stream == NULL) {
        memory_free(file);
        socket_close(socket);
        return number < 0 ? number : LINUX_NO_MEMORY;
    }
    set_number(number, file);
    return number;
}

// What the command line gave a program, as an open file.
static struct LinuxFile* make_first(struct Stream* stream, int flags) {
    enum LinuxFileKind kind = stream == NULL ? LINUX_TERMINAL : stream->kind == STREAM_FILE ? LINUX_FILE
        : stream->kind == STREAM_NOTHING ? LINUX_NULL : stream->kind == STREAM_SOCKET ? LINUX_SOCKET : LINUX_PIPE;
    struct LinuxFile* file = make_file(kind, stream != NULL && stream->is_adding ? flags | FLAG_APPEND : flags);

    if (file != NULL && stream != NULL) {
        file->stream = stream_keep(stream);
        file->file = stream->file;
    }
    return file;
}

bool linux_open_first(struct LinuxProgram* new_program, const struct Task* task) {
    struct LinuxFile* terminal = make_file(LINUX_TERMINAL, FLAG_BOTH);

    if (terminal == NULL) {
        return false;
    }
    new_program->numbers[2] = terminal;
    for (int i = 0; i < 2; i++) {
        struct Stream* stream = i == 0 ? task->input : task->output;

        if (stream == NULL) {
            terminal->users++;
            new_program->numbers[i] = terminal;
        } else {
            new_program->numbers[i] = make_first(stream, i == 0 ? FLAG_READ_ONLY : FLAG_WRITE_ONLY);
        }
    }
    return new_program->numbers[0] != NULL && new_program->numbers[1] != NULL;
}

int64_t linux_close(uint64_t number) {
    struct LinuxFile* file = linux_look_at_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    program()->numbers[number] = NULL;
    return release(file);
}

#define RANGE_OWN_LIST 2 // nobody else has the same one here
#define RANGE_ON_START 4

int64_t linux_close_range(uint32_t first, uint32_t last, int flags) {
    if (first > last || (flags & ~(RANGE_OWN_LIST | RANGE_ON_START))) {
        return LINUX_BAD_VALUE;
    }
    for (uint32_t i = first; i <= last && i < LINUX_FILES; i++) {
        if (flags & RANGE_ON_START) {
            program()->close_on_start[i] = true;
        } else {
            linux_close(i);
        }
    }
    return 0;
}

void linux_release_files(struct LinuxThread* thread) {
    for (int i = 0; i < LINUX_USED_FILES; i++) {
        struct LinuxFile* file = thread->used[i];

        if (file != NULL) {
            thread->used[i] = NULL;
            release(file);
        }
    }
}

void linux_close_all(struct LinuxProgram* ending) {
    for (int i = 0; i < LINUX_FILES; i++) {
        if (ending->numbers[i] != NULL) {
            release(ending->numbers[i]);
            ending->numbers[i] = NULL;
        }
    }
}

void linux_close_on_start(struct LinuxProgram* old) {
    for (int i = 0; i < LINUX_FILES; i++) {
        if (old->numbers[i] != NULL && old->close_on_start[i]) {
            release(old->numbers[i]);
            old->numbers[i] = NULL;
        }
    }
}

int64_t linux_copy_number(uint64_t number, uint64_t lowest, bool close_on_start) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (lowest >= LINUX_FILES) {
        return LINUX_BAD_VALUE;
    }

    int copy = find_number(lowest);
    if (copy >= 0) {
        file->users++;
        program()->numbers[copy] = file;
        program()->close_on_start[copy] = close_on_start;
    }
    return copy;
}

int64_t linux_set_number(uint64_t number, uint64_t wanted, bool close_on_start) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL || wanted >= LINUX_FILES) {
        return LINUX_BAD_FILE;
    }

    struct LinuxFile* old = program()->numbers[wanted];
    file->users++;
    program()->numbers[wanted] = file;
    program()->close_on_start[wanted] = close_on_start;
    if (old != NULL) {
        release(old);
    }
    return wanted;
}

// ---- Reading and writing ----

static bool must_stop() {
    return tasks_current()->is_stop_wanted;
}

static int64_t read_file(struct LinuxFile* file, uint64_t position, uint8_t* data, uint64_t size) {
    uint64_t total = 0;

    while (total < size && position + total < shared_file_size(file->file)) {
        uint64_t length = size - total < LINUX_BYTES_PER_TURN ? size - total : LINUX_BYTES_PER_TURN;
        uint32_t done;
        enum FatResult result = shared_file_read(file->file, position + total, data + total, length, &done);

        if (result != FAT_OK) {
            return total > 0 ? (int64_t) total : linux_problem(result);
        }
        total += done;
        if (must_stop()) {
            break;
        }
        if (total < size) {
            tasks_yield();
        }
    }

    return total;
}

// Fill the file with zeros up to a position after its end.
static int64_t fill_gap(struct SharedFile* file, uint64_t position) {
    static const uint8_t zeros[4096];

    for (uint32_t turn = 1; shared_file_size(file) < position; turn++) {
        uint64_t left = position - shared_file_size(file);
        uint32_t done;
        enum FatResult result = shared_file_write(file, shared_file_size(file), zeros, left < sizeof(zeros) ? left : sizeof(zeros), &done);

        if (result != FAT_OK) {
            return linux_problem(result);
        }
        if (must_stop()) {
            return LINUX_INTERRUPTED;
        }
        if (turn % 4 == 0) {
            tasks_yield();
        }
    }

    return 0;
}

static int64_t write_file(struct LinuxFile* file, uint64_t position, const uint8_t* data, uint64_t size) {
    uint64_t total = 0;

    if (size == 0) {
        return 0;
    }
    uint64_t most = fat_most_size(&shared_file_drive(file->file)->volume);
    if (position > most || size > most - position) {
        return LINUX_FILE_TOO_BIG;
    }

    while (total < size) {
        uint64_t length = size - total < LINUX_BYTES_PER_TURN ? size - total : LINUX_BYTES_PER_TURN;
        uint32_t done = 0;
        // someone else may have made it shorter meanwhile
        int64_t problem = fill_gap(file->file, position + total);

        if (problem == 0) {
            problem = linux_problem(shared_file_write(file->file, position + total, data + total, length, &done));
        }
        total += done;
        if (problem != 0) {
            return total > 0 ? (int64_t) total : problem;
        }
        if (must_stop()) {
            break;
        }
        if (total < size) {
            tasks_yield();
        }
    }

    return total;
}

static int64_t read_text(const struct LinuxFile* file, uint64_t position, uint8_t* data, uint64_t size) {
    uint64_t length = file->size;
    uint64_t left = position < length ? length - position : 0;

    size = size < left ? size : left;
    memcpy(data, file->data + length - left, size);
    return size;
}

static int64_t read_device(struct LinuxFile* file, uint8_t* data, uint64_t size) {
    if (file->kind == LINUX_TERMINAL) {
        if ((file->flags & FLAG_DONT_WAIT) && !linux_terminal_has_keys()) {
            return LINUX_TRY_AGAIN;
        }
        return linux_terminal_read(data, size);
    }
    if (file->kind == LINUX_NULL) {
        return 0;
    }

    uint64_t length = size < LINUX_BYTES_PER_TURN ? size : LINUX_BYTES_PER_TURN;
    if (file->kind == LINUX_ZERO) {
        memset(data, 0, length);
    } else {
        random_bytes(data, length);
    }
    return length;
}

static int64_t get_net_result(enum NetResult result) {
    switch (result) {
        case NET_REFUSED: return LINUX_REFUSED;
        case NET_CLOSED: return LINUX_CUT;
        case NET_TIMEOUT: return LINUX_TIME_IS_UP;
        case NET_UNREACHABLE: return LINUX_UNREACHABLE;
        default: return LINUX_NO_NETWORK;
    }
}

int64_t linux_stream_result(int64_t result, bool has_signal) {
    if (result <= SOCKET_NET_PROBLEM) {
        return get_net_result(SOCKET_NET_PROBLEM - result);
    }
    switch (result) {
        case SOCKET_NO_MEMORY: return LINUX_NO_MEMORY;
        case SOCKET_NAME_TAKEN: return LINUX_NAME_TAKEN;
        case SOCKET_NOT_CONNECTED: return LINUX_NOT_CONNECTED;
        case SOCKET_IS_CONNECTED: return LINUX_IS_CONNECTED;
        case SOCKET_WRONG_KIND: return LINUX_NOT_SUPPORTED;
        case SOCKET_BAD_ADDRESS: return LINUX_NOT_OUR_ADDRESS;
        case SOCKET_NOBODY: return LINUX_NOT_FOUND;
        case SOCKET_TOO_LONG: return LINUX_TOO_LONG_MESSAGE;
        case SOCKET_BUSY: return LINUX_IS_CONNECTING;
        case SOCKET_STARTED: return LINUX_STARTED;
        case STREAM_MUST_WAIT: return LINUX_TRY_AGAIN;
        case STREAM_INTERRUPTED: return LINUX_INTERRUPTED;
        case STREAM_NO_READER:
            if (has_signal) {
                tasks_interrupt(tasks_current(), SIGNAL_PIPE); // most programs end now
            }
            return LINUX_NO_READER;
        default: return result;
    }
}

// position is NULL to go on where the last read or write ended.
static int64_t read_any(uint64_t number, uint64_t address, uint64_t size, const uint64_t* position) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL || !linux_can_read(file)) {
        return LINUX_BAD_FILE;
    }
    if (file->kind == LINUX_FOLDER || file->kind == LINUX_PROC_FOLDER) {
        return LINUX_IS_A_FOLDER;
    }
    if (file->kind == LINUX_WATCH) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    if (linux_is_event(file)) {
        return position != NULL ? LINUX_CANT_SEEK : linux_use_event(file, address, size, false);
    }
    if (size == 0) {
        return 0;
    }
    if (position != NULL && (file->kind == LINUX_TERMINAL || is_flow(file))) {
        return LINUX_CANT_SEEK;
    }
    if (is_flow(file)) {
        int64_t result = stream_read(file->stream, (uint8_t*) address, size, !(file->flags & FLAG_DONT_WAIT));
        // for a socket that was never connected
        return result == SOCKET_WRONG_KIND ? LINUX_BAD_VALUE : linux_stream_result(result, true);
    }
    if (file->kind != LINUX_FILE && file->kind != LINUX_TEXT) {
        return read_device(file, (uint8_t*) address, size);
    }

    uint64_t* current = file->kind == LINUX_FILE ? &file->stream->position : &file->position;
    uint64_t start = position != NULL ? *position : *current;
    if (file->is_proc && (start == 0 || file->made == NULL)) {
        int64_t problem = linux_proc_fill(file); // programs read the same file again to see what is new

        if (problem != 0) {
            return problem;
        }
    }
    int64_t result = file->kind == LINUX_FILE ? read_file(file, start, (uint8_t*) address, size) : read_text(file, start, (uint8_t*) address, size);
    if (position == NULL && result > 0) {
        *current += result;
    }
    if (file->kind == LINUX_FILE && result > 0) {
        stream_tell(file->stream, FAT_WAS_READ);
    }
    return result;
}

static int64_t write_any(uint64_t number, uint64_t address, uint64_t size, const uint64_t* position) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL || !linux_can_write(file)) {
        return LINUX_BAD_FILE;
    }
    if (file->kind == LINUX_WATCH) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    if (linux_is_event(file)) {
        return position != NULL ? LINUX_CANT_SEEK : linux_use_event(file, address, size, true);
    }
    if (position != NULL && (file->kind == LINUX_TERMINAL || is_flow(file))) {
        return LINUX_CANT_SEEK;
    }
    if (file->kind == LINUX_TERMINAL) {
        return linux_terminal_write((const uint8_t*) address, size);
    }
    if (is_flow(file)) {
        return linux_stream_result(stream_write(file->stream, (const uint8_t*) address, size, !(file->flags & FLAG_DONT_WAIT)), true);
    }
    if (file->kind != LINUX_FILE) {
        return size; // thrown away
    }

    bool is_append = file->flags & FLAG_APPEND;
    uint64_t start = is_append ? shared_file_size(file->file) : position != NULL ? *position : file->stream->position;
    int64_t result = write_file(file, start, (const uint8_t*) address, size);
    if (position == NULL && result > 0) {
        file->stream->position = start + result;
    }
    if (result > 0) {
        stream_tell(file->stream, FAT_WAS_WRITTEN);
    }
    return result;
}

int64_t linux_read(uint64_t number, uint64_t address, uint64_t size) {
    return read_any(number, address, size, NULL);
}

int64_t linux_write(uint64_t number, uint64_t address, uint64_t size) {
    return write_any(number, address, size, NULL);
}

int64_t linux_read_at(uint64_t number, uint64_t address, uint64_t size, uint64_t position) {
    return (int64_t) position < 0 ? LINUX_BAD_VALUE : read_any(number, address, size, &position);
}

int64_t linux_write_at(uint64_t number, uint64_t address, uint64_t size, uint64_t position) {
    return (int64_t) position < 0 ? LINUX_BAD_VALUE : write_any(number, address, size, &position);
}

// Use several places in memory, one after the other.
struct ListItem {
    uint64_t address;
    uint64_t size;
};

static int64_t use_list(uint64_t number, uint64_t list, uint64_t count, int64_t (*use)(uint64_t, uint64_t, uint64_t)) {
    int64_t total = 0;

    if (linux_get_file(number) == NULL) {
        return LINUX_BAD_FILE;
    }
    if (count > MAX_LIST) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(list, count * sizeof(struct ListItem), false)) {
        return LINUX_BAD_ADDRESS;
    }

    for (uint64_t i = 0; i < count; i++) {
        struct ListItem item = ((const struct ListItem*) list)[i];
        int64_t result = item.size == 0 ? 0 : use(number, item.address, item.size);

        if (result < 0) {
            return total > 0 ? total : result;
        }
        total += result;
        if ((uint64_t) result < item.size) {
            break;
        }
    }

    return total;
}

int64_t linux_read_list(uint64_t number, uint64_t list, uint64_t count) {
    return use_list(number, list, count, linux_read);
}

int64_t linux_write_list(uint64_t number, uint64_t list, uint64_t count) {
    return use_list(number, list, count, linux_write);
}

// ---- Other things to do with open files ----

int64_t linux_seek(uint64_t number, int64_t offset, int from) {
    struct LinuxFile* file = linux_get_file(number);
    int64_t start;

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (file->kind == LINUX_TERMINAL || is_flow(file)) {
        return LINUX_CANT_SEEK;
    }
    uint64_t* position = file->kind == LINUX_FILE ? &file->stream->position : &file->position;
    switch (from) {
        case 0: start = 0; break;
        case 1: start = *position; break;
        case 2: start = file->kind == LINUX_FILE ? shared_file_size(file->file) : file->kind == LINUX_TEXT ? file->size : 0; break;
        default: return LINUX_BAD_VALUE;
    }

    // start is never negative
    if (offset < -start || offset > INT64_MAX - start) {
        return LINUX_BAD_VALUE;
    }
    *position = start + offset;
    return *position;
}

static int64_t set_size(struct LinuxFile* file, int64_t size) {
    struct Location place = { .drive = shared_file_drive(file->file) };

    if ((uint64_t) size > fat_most_size(&place.drive->volume)) {
        return LINUX_FILE_TOO_BIG;
    }
    if ((uint64_t) size >= shared_file_size(file->file)) {
        return fill_gap(file->file, size);
    }
    if (open_files_is_read(&place, shared_file_entry(file->file))) {
        return LINUX_FILE_IN_USE;
    }
    return linux_problem(shared_file_cut(file->file, size));
}

int64_t linux_cut(uint64_t number, int64_t size) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (size < 0 || file->kind != LINUX_FILE || !linux_can_write(file)) {
        return LINUX_BAD_VALUE;
    }
    int64_t result = set_size(file, size);
    if (result == 0) {
        stream_tell(file->stream, FAT_WAS_WRITTEN);
    }
    return result;
}

int64_t linux_cut_path(uint64_t path, int64_t size) {
    if (size < 0) {
        return LINUX_BAD_VALUE;
    }

    struct LinuxFile file = { .kind = LINUX_FILE };
    struct Location location;
    struct FatEntry entry;
    enum FatResult problem;
    int64_t result = linux_find_path(LINUX_CURRENT_FOLDER, path, &location);

    if (result == 0) {
        result = linux_find_entry(&location, &entry);
    }
    if (result != 0) {
        return result;
    }
    if (entry.is_folder) {
        return LINUX_IS_A_FOLDER;
    }
    problem = entry.is_read_only ? FAT_READ_ONLY : permissions_check(&location, ACCESS_WRITE);
    if (problem != FAT_OK) {
        return linux_problem(problem);
    }
    file.file = shared_file_open(&location, &problem);
    if (file.file == NULL) {
        return problem == FAT_OK ? LINUX_NO_MEMORY : linux_problem(problem);
    }
    result = set_size(&file, size);
    if (result == 0) {
        fat_tell(&location.drive->volume, shared_file_entry(file.file), FAT_WAS_WRITTEN);
    }
    problem = shared_file_close(file.file);
    return result < 0 ? result : linux_problem(problem);
}

int64_t linux_save(uint64_t number) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (file->kind == LINUX_FOLDER) {
        return 0; // those are never kept back
    }
    return file->kind == LINUX_FILE ? linux_problem(shared_file_save(file->file)) : LINUX_BAD_VALUE;
}

#define SETTING_COPY 0
#define SETTING_GET_CLOSE 1
#define SETTING_SET_CLOSE 2
#define SETTING_GET_FLAGS 3
#define SETTING_SET_FLAGS 4
#define SETTING_COPY_CLOSE 1030

int64_t linux_file_settings(uint64_t number, int command, uint64_t value) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    switch (command) {
        case SETTING_COPY: return linux_copy_number(number, value, false);
        case SETTING_COPY_CLOSE: return linux_copy_number(number, value, true);
        case SETTING_GET_CLOSE: return program()->close_on_start[number];
        case SETTING_SET_CLOSE:
            program()->close_on_start[number] = value & 1;
            return 0;
        case SETTING_GET_FLAGS:
            return file->flags & (FLAG_ACCESS | FLAGS_THAT_CHANGE | FLAG_FOLDER);
        case SETTING_SET_FLAGS:
            file->flags = (file->flags & ~FLAGS_THAT_CHANGE) | (value & FLAGS_THAT_CHANGE);
            if (file->stream != NULL) {
                file->stream->is_adding = value & FLAG_APPEND;
            }
            return 0;
        default: return LINUX_BAD_VALUE;
    }
}

#define GET_WAITING 0x541B
#define SET_DONT_WAIT 0x5421

int64_t linux_device_settings(uint64_t number, uint64_t command, uint64_t address) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (command == SET_DONT_WAIT) {
        if (!user_memory_check(address, sizeof(uint32_t), false)) {
            return LINUX_BAD_ADDRESS;
        }
        file->flags = *(const uint32_t*) address != 0 ? file->flags | FLAG_DONT_WAIT : file->flags & ~FLAG_DONT_WAIT;
        return 0;
    }
    if ((is_flow(file) || file->kind == LINUX_CHANGES) && command == GET_WAITING) {
        if (!user_memory_check(address, sizeof(uint32_t), true)) {
            return LINUX_BAD_ADDRESS;
        }
        *(uint32_t*) address = is_flow(file) ? stream_waiting(file->stream) : linux_changes_size(file->changes);
        return 0;
    }
    return file->kind == LINUX_TERMINAL ? linux_terminal_settings(command, address) : LINUX_NOT_A_TERMINAL;
}
