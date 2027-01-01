#include "linux_calls.h"
#include "open_files.h"
#include "permissions.h"
#include "random.h"
#include "shared_files.h"
#include "string.h"
#include "user_memory.h"

#define FLAG_ACCESS 03 // these two bits: read, write or both
#define FLAG_READ_ONLY 0
#define FLAG_WRITE_ONLY 1
#define FLAG_CREATE 0100
#define FLAG_NEW 0200 // it must not exist yet
#define FLAG_EMPTY 01000
#define FLAG_APPEND 02000
#define FLAG_FOLDER 0200000
#define FLAG_CLOSE_ON_START 02000000
#define FLAGS_THAT_CHANGE (FLAG_APPEND | 04000) // also O_NONBLOCK

#define MAX_LIST 1024

static struct LinuxProgram* program() {
    return tasks_current()->linux_program;
}

struct LinuxFile* linux_get_file(uint64_t number) {
    return number < LINUX_FILES ? program()->numbers[number] : NULL;
}

static bool can_read(const struct LinuxFile* file) {
    return (file->flags & FLAG_ACCESS) != FLAG_WRITE_ONLY;
}

static bool can_write(const struct LinuxFile* file) {
    return (file->flags & FLAG_ACCESS) != FLAG_READ_ONLY;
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

static enum LinuxFileKind find_device(const char* name) {
    return strcmp(name, "/dev/null") == 0 ? LINUX_NULL
        : strcmp(name, "/dev/zero") == 0 ? LINUX_ZERO
        : strcmp(name, "/dev/tty") == 0 ? LINUX_TERMINAL
        : strcmp(name, "/dev/random") == 0 || strcmp(name, "/dev/urandom") == 0 ? LINUX_RANDOM
        : LINUX_NOTHING;
}

// Open what is at a location, which may have to be made first.
static int64_t open_location(struct LinuxFile* file, const struct Location* location) {
    struct FatVolume* volume = &location->drive->volume;
    struct FatEntry entry;
    bool is_writing = can_write(file) || (file->flags & FLAG_EMPTY);
    enum FatResult result = permissions_check(location, ACCESS_READ);

    if (result == FAT_OK) {
        result = fat_find(volume, location->path, &entry);
    }
    if (result == FAT_NOT_FOUND && (file->flags & FLAG_CREATE)) {
        result = permissions_check(location, ACCESS_WRITE);
        if (result == FAT_OK) {
            result = fat_write_whole(volume, location->path, NULL, 0);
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
    file->kind = LINUX_FILE;
    if (file->flags & FLAG_EMPTY) {
        result = shared_file_cut(file->file, 0);
        if (result != FAT_OK) {
            shared_file_close(file->file);
            return linux_problem(result);
        }
    }
    return 0;
}

int64_t linux_open(int folder, uint64_t path, int flags) {
    struct Location location;
    struct LinuxFile* file = program()->files;
    char start[16];
    int number = find_number(0);

    if (number < 0) {
        return number;
    }
    while (file->kind != LINUX_NOTHING) {
        file++; // there are as many as numbers, so one is free
    }

    memset(file, 0, sizeof(*file));
    file->flags = flags;
    enum LinuxFileKind device = user_memory_copy_text(path, start, sizeof(start)) ? find_device(start) : LINUX_NOTHING;
    if (device != LINUX_NOTHING) {
        file->kind = device;
    } else {
        int64_t result = linux_find_path(folder, path, &location);
        if (result == 0) {
            result = open_location(file, &location);
        }
        if (result < 0) {
            file->kind = LINUX_NOTHING;
            return result;
        }
    }

    file->users = 1;
    program()->numbers[number] = file;
    program()->close_on_start[number] = flags & FLAG_CLOSE_ON_START;
    return number;
}

static int64_t release(struct LinuxFile* file) {
    enum FatResult result = FAT_OK;

    if (--file->users > 0) {
        return 0;
    }
    if (file->kind == LINUX_FILE) {
        result = shared_file_close(file->file);
    }
    file->kind = LINUX_NOTHING;
    return linux_problem(result);
}

int64_t linux_close(uint64_t number) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    program()->numbers[number] = NULL;
    return release(file);
}

void linux_close_all(struct LinuxProgram* ending) {
    for (int i = 0; i < LINUX_FILES; i++) {
        if (ending->numbers[i] != NULL) {
            release(ending->numbers[i]);
            ending->numbers[i] = NULL;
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

    file->users++;
    if (program()->numbers[wanted] != NULL) {
        release(program()->numbers[wanted]);
    }
    program()->numbers[wanted] = file;
    program()->close_on_start[wanted] = close_on_start;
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
    if (position > UINT32_MAX || size > UINT32_MAX - position) {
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

static int64_t read_device(struct LinuxFile* file, uint8_t* data, uint64_t size) {
    if (file->kind == LINUX_TERMINAL) {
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

// position is NULL to go on where the last read or write ended.
static int64_t read_any(uint64_t number, uint64_t address, uint64_t size, const uint64_t* position) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL || !can_read(file)) {
        return LINUX_BAD_FILE;
    }
    if (file->kind == LINUX_FOLDER) {
        return LINUX_IS_A_FOLDER;
    }
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    if (size == 0) {
        return 0;
    }
    if (file->kind != LINUX_FILE) {
        return position != NULL && file->kind == LINUX_TERMINAL ? LINUX_CANT_SEEK : read_device(file, (uint8_t*) address, size);
    }

    int64_t result = read_file(file, position != NULL ? *position : file->position, (uint8_t*) address, size);
    if (position == NULL && result > 0) {
        file->position += result;
    }
    return result;
}

static int64_t write_any(uint64_t number, uint64_t address, uint64_t size, const uint64_t* position) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL || !can_write(file)) {
        return LINUX_BAD_FILE;
    }
    if (!user_memory_check(address, size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    if (file->kind == LINUX_TERMINAL) {
        return position != NULL ? LINUX_CANT_SEEK : linux_terminal_write((const uint8_t*) address, size);
    }
    if (file->kind != LINUX_FILE) {
        return size; // thrown away
    }

    bool is_append = file->flags & FLAG_APPEND;
    uint64_t start = is_append ? shared_file_size(file->file) : position != NULL ? *position : file->position;
    int64_t result = write_file(file, start, (const uint8_t*) address, size);
    if (position == NULL && result > 0) {
        file->position = start + result;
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
    if (file->kind == LINUX_TERMINAL) {
        return LINUX_CANT_SEEK;
    }
    switch (from) {
        case 0: start = 0; break;
        case 1: start = file->position; break;
        case 2: start = file->kind == LINUX_FILE ? shared_file_size(file->file) : 0; break;
        default: return LINUX_BAD_VALUE;
    }

    // start is never negative
    if (offset < -start || offset > INT64_MAX - start) {
        return LINUX_BAD_VALUE;
    }
    file->position = start + offset;
    return file->position;
}

static int64_t set_size(struct LinuxFile* file, int64_t size) {
    struct Location place = { .drive = shared_file_drive(file->file) };

    if (size > UINT32_MAX) {
        return LINUX_FILE_TOO_BIG;
    }
    if (size >= shared_file_size(file->file)) {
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
    if (size < 0 || file->kind != LINUX_FILE || !can_write(file)) {
        return LINUX_BAD_VALUE;
    }
    return set_size(file, size);
}

int64_t linux_cut_path(uint64_t path, int64_t size) {
    if (size < 0) {
        return LINUX_BAD_VALUE;
    }

    int64_t number = linux_open(LINUX_CURRENT_FOLDER, path, FLAG_WRITE_ONLY);
    if (number < 0) {
        return number;
    }
    int64_t result = linux_cut(number, size);
    int64_t close_result = linux_close(number);
    return result < 0 ? result : close_result;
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
            return 0;
        default: return LINUX_BAD_VALUE;
    }
}

int64_t linux_device_settings(uint64_t number, uint64_t command, uint64_t address) {
    struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    return file->kind == LINUX_TERMINAL ? linux_terminal_settings(command, address) : LINUX_NOT_A_TERMINAL;
}
