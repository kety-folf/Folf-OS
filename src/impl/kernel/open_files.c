#include "open_files.h"
#include "fat.h"
#include "location.h"
#include "memory.h"
#include "net.h"
#include "permissions.h"
#include "shared_files.h"
#include "sockets.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"

#define MAX_FILES 16
#define MOST_AT_ONCE (1 << 20)

// The file system works with whole sectors, so each file has one here that is
// partly used.
struct OpenFile {
    bool is_open;
    bool is_new;
    struct Stream* pipe; // if it is the end of one, or a socket, and nothing below matters
    struct Location location;
    struct FatEntry entry; // unless it is new
    struct FatFile file;
    enum FatResult result; // the first problem with a new file
    uint32_t position;
    uint32_t length;
    uint8_t sector[SECTOR_SIZE];
};

bool open_files_init(struct Task* task) {
    task->files = memory_alloc(MAX_FILES * sizeof(struct OpenFile));
    return task->files != NULL;
}

const char* problem_text(int64_t problem) {
    switch (problem) {
        case PROBLEM_BAD_FILE: return "that file is not open";
        case PROBLEM_TOO_MANY_FILES: return "too many files are open";
        case PROBLEM_BAD_ADDRESS: return "bad memory address";
        case PROBLEM_BAD_CALL: return "unknown system call";
        case PROBLEM_BAD_PATH: return "no such drive, or the path is too long";
        case PROBLEM_IN_USE: return "the file is in use";
        case PROBLEM_NO_MEMORY: return "not enough memory";
        case PROBLEM_NO_DESKTOP: return "this only works on the desktop";
        case PROBLEM_NO_READER: return "nobody reads the other end";
        case PROBLEM_NO_PROGRAM: return "there is no such program";
        case PROBLEM_CANT_START: return "the program couldn't start";
        case PROBLEM_NAME_TAKEN: return "another program already uses that name or port";
        case PROBLEM_NOBODY: return "no program has that name";
        case PROBLEM_NOT_CONNECTED: return "it is not connected";
        case PROBLEM_ACCOUNT: return "the accounts didn't change";
        case PROBLEM_OTHER_PLACE: return "it has to be copied to get there";
        case PROBLEM_NO_SOUND: return "no sound card was found";
        case PROBLEM_TOO_MANY_SOUNDS: return "too many programs play something";
        case PROBLEM_WEB: return "couldn't get it from the web";
    }

    if (problem <= PROBLEM_NET && problem >= PROBLEM_NET - NET_WAITING) {
        return net_error(PROBLEM_NET - problem);
    }
    return problem <= 0 && problem >= -FAT_CANT_READ ? fat_error(-problem) : "unknown problem";
}

int64_t problem_from_stream(int64_t result) {
    if (result <= SOCKET_NET_PROBLEM) {
        return PROBLEM_NET - (SOCKET_NET_PROBLEM - result);
    }
    switch (result) {
        case STREAM_INTERRUPTED: return 0; // the program ends now
        case STREAM_NO_READER: return PROBLEM_NO_READER;
        case SOCKET_NO_MEMORY: return PROBLEM_NO_MEMORY;
        case SOCKET_NAME_TAKEN: return PROBLEM_NAME_TAKEN;
        case SOCKET_NOBODY: return PROBLEM_NOBODY;
        default: return result <= STREAM_NO_READER ? PROBLEM_NOT_CONNECTED : result;
    }
}

static struct OpenFile* get_file(uint64_t number, bool is_new) {
    struct OpenFile* files = tasks_current()->files;

    if (number >= MAX_FILES || !files[number].is_open || files[number].is_new != is_new) {
        return NULL;
    }

    return &files[number];
}

static int find_number(int lowest) {
    const struct OpenFile* files = tasks_current()->files;

    while (lowest < MAX_FILES && files[lowest].is_open) {
        lowest++;
    }
    return lowest;
}

static int64_t open_file(const char* path, bool is_new) {
    struct OpenFile* files = tasks_current()->files;
    int number = find_number(0);

    if (number >= MAX_FILES) {
        return PROBLEM_TOO_MANY_FILES;
    }

    struct OpenFile* file = &files[number];
    memset(file, 0, sizeof(*file));
    if (location_find(path, &file->location) != NULL) {
        return PROBLEM_BAD_PATH;
    }

    struct FatVolume* volume = &file->location.drive->volume;
    enum FatResult result = permissions_check(&file->location, is_new ? ACCESS_WRITE : ACCESS_READ);
    if (result != FAT_OK) {
        return -(int64_t) result;
    }

    if (is_new) {
        result = fat_can_create(volume, file->location.path);
    } else {
        result = fat_find(volume, file->location.path, &file->entry);
        if (result == FAT_OK && file->entry.is_folder) {
            result = FAT_IS_A_FOLDER;
        }
    }
    if (result != FAT_OK) {
        return -(int64_t) result;
    }

    if (is_new) {
        fat_create(volume, &file->file);
    } else {
        fat_open(volume, &file->entry, &file->file);
    }
    file->is_new = is_new;
    file->is_open = true;
    return number;
}

int64_t open_files_open(const char* path) {
    return open_file(path, false);
}

int64_t open_files_create(const char* path) {
    return open_file(path, true);
}

int64_t open_files_make_pipe(int32_t* reader, int32_t* writer) {
    struct OpenFile* files = tasks_current()->files;
    struct Stream* ends[2];
    int first = find_number(0);
    int second = find_number(first + 1);

    if (second >= MAX_FILES) {
        return PROBLEM_TOO_MANY_FILES;
    }
    if (!stream_make_pipe(&ends[0], &ends[1])) {
        return PROBLEM_NO_MEMORY;
    }
    files[first] = (struct OpenFile) { .is_open = true, .pipe = ends[0] };
    files[second] = (struct OpenFile) { .is_open = true, .is_new = true, .pipe = ends[1] };
    *reader = first;
    *writer = second;
    return 0;
}

struct Stream* open_files_get_pipe(uint64_t number, bool is_writer) {
    const struct OpenFile* files = tasks_current()->files;

    if (number >= MAX_FILES || !files[number].is_open || files[number].pipe == NULL) {
        return NULL;
    }
    return files[number].is_new == is_writer || files[number].pipe->kind == STREAM_SOCKET ? files[number].pipe : NULL;
}

int64_t open_files_add(struct Stream* socket) {
    int number = find_number(0);

    if (number >= MAX_FILES) {
        return PROBLEM_TOO_MANY_FILES;
    }
    tasks_current()->files[number] = (struct OpenFile) { .is_open = true, .pipe = socket };
    return number;
}

bool open_files_is_open(uint64_t number) {
    return number < MAX_FILES && tasks_current()->files[number].is_open;
}

int64_t open_files_read(uint64_t number, uint8_t* data, uint64_t size) {
    struct OpenFile* file = get_file(number, false);
    uint64_t done = 0;

    if (file == NULL) {
        return PROBLEM_BAD_FILE;
    }

    while (done < size) {
        if (file->position == file->length) {
            enum FatResult result = fat_read(&file->file, file->sector, &file->length);

            file->position = 0;
            if (result != FAT_OK) {
                file->length = 0;
                return -(int64_t) result;
            }
            if (file->length == 0) {
                break;
            }
        }

        uint64_t length = file->length - file->position;
        if (length > size - done) {
            length = size - done;
        }
        memcpy(data + done, file->sector + file->position, length);
        file->position += length;
        done += length;
    }

    return done;
}

int64_t open_files_write(uint64_t number, const uint8_t* data, uint64_t size) {
    struct OpenFile* file = get_file(number, true);
    uint64_t done = 0;

    if (file == NULL) {
        return PROBLEM_BAD_FILE;
    }

    while (done < size && file->result == FAT_OK) {
        if (file->length == 0 && size - done >= SECTOR_SIZE) {
            uint64_t whole = (size - done < MOST_AT_ONCE ? size - done : MOST_AT_ONCE) / SECTOR_SIZE * SECTOR_SIZE;

            file->result = fat_write_many(&file->file, data + done, whole);
            done += whole;
            continue;
        }

        uint64_t length = SECTOR_SIZE - file->length;
        if (length > size - done) {
            length = size - done;
        }
        memcpy(file->sector + file->length, data + done, length);
        file->length += length;
        done += length;

        if (file->length == SECTOR_SIZE) {
            file->result = fat_write(&file->file, file->sector, SECTOR_SIZE);
            file->length = 0;
        }
    }

    return file->result == FAT_OK ? (int64_t) done : -(int64_t) file->result;
}

static int64_t close_file(struct OpenFile* file, bool keep_new) {
    enum FatResult result = FAT_OK;

    file->is_open = false;
    if (file->pipe != NULL) {
        stream_release(file->pipe);
        return 0;
    }
    if (!file->is_new) {
        return 0;
    }

    result = file->result;
    if (keep_new && result == FAT_OK) {
        result = fat_write(&file->file, file->sector, file->length);
        if (result == FAT_OK) {
            result = fat_finish(&file->file, file->location.path);
        }
    }
    if (!keep_new || result != FAT_OK) {
        fat_cancel(&file->file);
    }

    return -(int64_t) result;
}

int64_t open_files_close(uint64_t number) {
    struct OpenFile* files = tasks_current()->files;

    if (number >= MAX_FILES || !files[number].is_open) {
        return PROBLEM_BAD_FILE;
    }

    return close_file(&files[number], true);
}

bool open_files_is_used(const struct Location* location, const struct FatEntry* entry) {
    return open_files_is_read(location, entry) || shared_files_is_used(location->drive, entry);
}

bool open_files_is_drive_used(const struct Drive* drive) {
    for (int i = 0; i < MAX_TASKS; i++) {
        const struct OpenFile* files = tasks_get(i)->files;

        for (int j = 0; files != NULL && j < MAX_FILES; j++) {
            if (files[j].is_open && files[j].pipe == NULL && files[j].location.drive == drive) {
                return true;
            }
        }
    }

    return false;
}

bool open_files_is_read(const struct Location* location, const struct FatEntry* entry) {
    for (int i = 0; i < MAX_TASKS; i++) {
        const struct OpenFile* files = tasks_get(i)->files;

        for (int j = 0; files != NULL && j < MAX_FILES; j++) {
            if (files[j].is_open && !files[j].is_new && files[j].pipe == NULL && files[j].location.drive == location->drive
                && fat_is_same(&files[j].entry, entry)) {
                return true;
            }
        }
    }

    return false;
}

int64_t open_files_remove(const char* path) {
    struct Location location;
    struct FatEntry entry;

    if (location_find_name(path, &location) != NULL) {
        return PROBLEM_BAD_PATH;
    }

    enum FatResult result = permissions_check(&location, ACCESS_NAME);
    if (result == FAT_OK) {
        result = fat_find(&location.drive->volume, location.path, &entry);
    }
    if (result == FAT_OK && entry.is_folder) {
        result = FAT_IS_A_FOLDER;
    }
    if (result != FAT_OK) {
        return -(int64_t) result;
    }

    if (open_files_is_used(&location, &entry)) {
        return PROBLEM_IN_USE;
    }

    return -(int64_t) fat_remove(&location.drive->volume, &entry);
}

void open_files_end(bool keep_new) {
    struct Task* task = tasks_current();

    for (int i = 0; i < MAX_FILES; i++) {
        if (task->files[i].is_open) {
            close_file(&task->files[i], keep_new);
        }
    }

    memory_free(task->files);
    task->files = NULL;
}
