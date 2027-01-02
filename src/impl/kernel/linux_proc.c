#include "linux_proc.h"
#include "console.h"
#include "linux_calls.h"
#include "memory.h"
#include "streams.h"
#include "string.h"
#include "terminals.h"
#include "user_memory.h"

// Linux programs read about the computer and other programs in /proc, which looks like a
// folder with files. Nothing there is on a disk: the text is made when a program reads it
// (see linux_proc_text.c). The names of open files in /dev are here too.

// ---- Finding things ----

struct Place {
    enum LinuxProcKind kind;
    const struct Task* task; // NULL for the computer, and for the link "self"
    int file; // in one of the lists, or -1
    int number; // of an open file, or -1
    const char* folder; // like "sys/kernel"
};

static bool read_number(const char* text, size_t length, int* number) {
    *number = 0;
    for (size_t i = 0; i < length; i++) {
        if (text[i] < '0' || text[i] > '9' || i >= 6 || (i > 0 && text[0] == '0')) {
            return false;
        }
        *number = *number * 10 + text[i] - '0';
    }
    return length > 0;
}

static size_t get_part_length(const char* text) {
    size_t length = 0;

    while (text[length] != '\0' && text[length] != '/') {
        length++;
    }
    return length;
}

static bool is_part(const char* text, size_t length, const char* name) {
    return strlen(name) == length && memcmp(text, name, length) == 0;
}

static struct Place find_in_program(const struct Task* task, const char* rest) {
    struct Place place = { PROC_NOTHING, task, -1, -1, "" };
    size_t length = get_part_length(rest);

    if (length == 0) {
        place.kind = PROC_FOLDER;
        return place;
    }
    for (int i = 0; i < NUM_PROGRAM_FILES; i++) {
        if (is_part(rest, length, program_files[i].name)) {
            place.file = i;
        }
    }
    if (place.file < 0) {
        return place;
    }
    const struct ProgramFile* file = &program_files[place.file];
    if (rest[length] == '\0') {
        place.kind = file->is_folder ? PROC_FOLDER : file->write != NULL ? PROC_FILE : PROC_LINK;
        // our own programs have no such files
        if (file->write == NULL && task->linux_program == NULL) {
            place.kind = PROC_NOTHING;
        }
    } else if (file->is_folder && read_number(rest + length + 1, strlen(rest + length + 1), &place.number) && place.number < LINUX_FILES
        && task->linux_program != NULL && task->linux_program->numbers[place.number] != NULL) {
        place.kind = PROC_LINK;
    }
    return place;
}

// The name is what comes after "/proc/".
static struct Place find_place(const char* name) {
    struct Place place = { PROC_NOTHING, NULL, -1, -1, name };
    size_t length = get_part_length(name);
    size_t whole = strlen(name);
    int number;

    if (whole == 0) {
        place.kind = PROC_FOLDER;
        return place;
    }
    if (strcmp(name, "self") == 0) {
        place.kind = PROC_LINK;
        return place;
    }
    if (read_number(name, length, &number)) {
        if (number > 0 && number < MAX_TASKS && proc_is_shown(tasks_get(number))) {
            return find_in_program(tasks_get(number), name + length + (name[length] == '/'));
        }
        return place;
    }
    for (int i = 0; i < NUM_SYSTEM_FILES; i++) {
        if (strcmp(name, system_files[i].name) == 0) {
            place.kind = PROC_FILE;
            place.file = i;
        } else if (strlen(system_files[i].name) > whole && memcmp(name, system_files[i].name, whole) == 0 && system_files[i].name[whole] == '/') {
            place.kind = PROC_FOLDER;
        }
    }
    return place;
}

static void write_own_number(char* text) {
    struct Text number = { 0 };

    text_add_number(&number, tasks_number(tasks_program(tasks_current())));
    memcpy(text, number.data, number.size);
    text[number.size] = '\0';
    memory_free(number.data);
}

// Put a path together without ".", ".." and "self", except that "self" can be the last part
// if it isn't followed. False if it is too long.
static bool join(const char* path, bool follows, char name[LINUX_TEXT_SIZE]) {
    size_t used = strlen(name);

    while (*path != '\0') {
        char number[16];
        size_t length = get_part_length(path);
        const char* part = path;
        size_t part_length = length;

        path += length;
        while (*path == '/') {
            path++;
        }
        if (length == 0 || is_part(part, length, ".")) {
            continue;
        }
        if (is_part(part, length, "..")) {
            while (used > 0 && name[--used] != '/') { }
            name[used] = '\0';
            continue;
        }
        if (used == 0 && (follows || *path != '\0') && is_part(part, length, "self")) {
            write_own_number(number);
            part = number;
            part_length = strlen(number);
        }
        if (used + part_length + 2 > LINUX_TEXT_SIZE) {
            return false;
        }
        if (used > 0) {
            name[used++] = '/';
        }
        memcpy(name + used, part, part_length);
        used += part_length;
        name[used] = '\0';
    }
    return true;
}

static const char* skip_start(const char* path, const char* start) {
    size_t length = strlen(start);

    return memcmp(path, start, length) == 0 && (path[length] == '\0' || path[length] == '/') ? path + length : NULL;
}

bool linux_proc_find(int folder, uint64_t path, bool follows, char name[LINUX_TEXT_SIZE]) {
    static const char* const names[][2] = {
        { "/proc", "" }, { "/dev/fd", "self/fd" }, { "/dev/stdin", "self/fd/0" }, { "/dev/stdout", "self/fd/1" }, { "/dev/stderr", "self/fd/2" },
    };
    char text[LINUX_TEXT_SIZE] = { 0 };

    if (!user_memory_copy_text(path, text, sizeof(text))) {
        return false;
    }
    name[0] = '\0';
    if (text[0] == '/') {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            const char* rest = skip_start(text, names[i][0]);

            if (rest != NULL) {
                while (*rest == '/') {
                    rest++;
                }
                return join(names[i][1], true, name) && join(rest, follows, name);
            }
        }
        return false;
    }
    const struct LinuxFile* file = folder != LINUX_CURRENT_FOLDER ? linux_get_file(folder) : NULL;
    if (file == NULL || file->kind != LINUX_PROC_FOLDER || text[0] == '\0') {
        return false;
    }
    memcpy(name, file->text, LINUX_TEXT_SIZE);
    return join(text, follows, name);
}

enum LinuxProcKind linux_proc_kind(const char* name) {
    return find_place(name).kind;
}

// ---- Links ----

static const char* get_kind_name(enum LinuxFileKind kind) {
    switch (kind) {
        case LINUX_NULL: return "/dev/null";
        case LINUX_ZERO: return "/dev/zero";
        case LINUX_RANDOM: return "/dev/urandom";
        case LINUX_PIPE: return "pipe:[";
        case LINUX_SOCKET: return "socket:[";
        case LINUX_WATCH: return "anon_inode:[eventpoll]";
        case LINUX_COUNTER: return "anon_inode:[eventfd]";
        case LINUX_TIMER: return "anon_inode:[timerfd]";
        case LINUX_SIGNALS_FILE: return "anon_inode:[signalfd]";
        case LINUX_CHANGES: return "anon_inode:inotify";
        case LINUX_TERMINAL: return "/dev/pts/";
        default: return "/";
    }
}

static void write_file_name(struct Text* text, const struct LinuxFile* file, int number) {
    if (file->kind == LINUX_FILE || file->kind == LINUX_FOLDER) {
        text_add(text, file->folder.path[0] != '\0' ? file->folder.path : "/");
        return;
    }
    if (file->kind == LINUX_TEXT || file->kind == LINUX_PROC_FOLDER) {
        text_add(text, file->kind == LINUX_PROC_FOLDER || file->is_proc ? "/proc/" : "/etc/");
        text_add(text, file->kind == LINUX_PROC_FOLDER || file->is_proc ? file->text : "");
        return;
    }
    if (file->kind == LINUX_TERMINAL && file->stream != NULL) {
        bool is_keeper = file->stream->terminal_end == TERMINAL_KEEPER;

        text_add(text, is_keeper ? "/dev/ptmx" : "/dev/pts/");
        if (!is_keeper) {
            text_add_number(text, terminal_number(file->stream->terminal));
        }
        return;
    }
    text_add(text, get_kind_name(file->kind));
    if (file->kind == LINUX_TERMINAL) {
        text_add_number(text, console_number(file->input->console));
    } else if (file->kind == LINUX_PIPE || file->kind == LINUX_SOCKET) {
        text_add_line(text, "", number, "]");
    }
}

static const struct LinuxFile* get_linked(const struct Place* place) {
    return place->number >= 0 ? place->task->linux_program->numbers[place->number] : NULL;
}

// Where "exe" and the others lead to. NULL if it isn't one of those.
static const struct Location* get_location(const struct Place* place) {
    static struct Location top = { .path = "/" };

    if (place->task == NULL || place->number >= 0) {
        return NULL;
    }
    switch (program_files[place->file].name[0]) {
        case 'c': return &place->task->folder;
        case 'e': return &place->task->linux_program->file;
        default:
            top.drive = place->task->folder.drive;
            return &top;
    }
}

int64_t linux_proc_read_link(const char* name, uint64_t address, uint64_t size) {
    struct Place place = find_place(name);
    struct Text text = { 0 };

    if (place.kind != PROC_LINK) {
        return place.kind == PROC_NOTHING ? LINUX_NOT_FOUND : LINUX_BAD_VALUE;
    }
    if ((int64_t) size <= 0) {
        return LINUX_BAD_VALUE;
    }
    if (place.task != NULL && place.task->identity != tasks_current()->identity) {
        return LINUX_NO_PERMISSION; // a service, or what someone else is doing
    }
    if (place.task == NULL) {
        text_add_number(&text, tasks_number(tasks_program(tasks_current())));
    } else if (place.number >= 0) {
        write_file_name(&text, get_linked(&place), place.number);
    } else {
        text_add(&text, get_location(&place)->path);
    }
    size = size < text.size ? size : text.size;
    bool is_good = user_memory_check(address, size, true);
    if (is_good) {
        memcpy((void*) address, text.data, size);
    }
    memory_free(text.data);
    return is_good ? (int64_t) size : LINUX_BAD_ADDRESS;
}

struct LinuxFile* linux_proc_follow(const char* name, struct Location* location) {
    struct Place place = find_place(name);

    if (place.kind == PROC_LINK && get_location(&place) != NULL) {
        *location = *get_location(&place);
    }
    // only its own: others could have something open that this program may not see
    return place.kind == PROC_LINK && place.number >= 0 && place.task == tasks_program(tasks_current()) ? (struct LinuxFile*) get_linked(&place) : NULL;
}

// ---- Files and folders ----

int64_t linux_proc_fill(struct LinuxFile* file) {
    struct Place place = find_place(file->text);
    struct Text text = { 0 };

    if (place.kind != PROC_FILE) {
        return LINUX_NO_PROGRAM; // it has ended
    }
    if (place.task == NULL) {
        system_files[place.file].write(&text);
    } else {
        program_files[place.file].write(&text, place.task);
    }
    memory_free(file->made);
    file->made = text.data;
    file->data = (const uint8_t*) text.data;
    file->size = text.size;
    return 0;
}

// The first part of a name of the computer's files that is in this folder, or NULL
static const char* get_name_in(const char* folder, int number, size_t* length) {
    size_t start = strlen(folder);
    const char* name = system_files[number].name;

    if (start > 0) {
        if (strlen(name) <= start || memcmp(name, folder, start) != 0 || name[start] != '/') {
            return NULL;
        }
        name += start + 1;
    }
    *length = get_part_length(name);
    return name;
}

// The same, but each name only once: NULL if the one before had it too.
static const char* get_child(const char* folder, int number, size_t* length) {
    const char* name = get_name_in(folder, number, length);
    size_t old_length;
    const char* old = number > 0 ? get_name_in(folder, number - 1, &old_length) : NULL;

    return name != NULL && old != NULL && old_length == *length && memcmp(old, name, old_length) == 0 ? NULL : name;
}

#define ITEM_FOLDER 4
#define ITEM_FILE 8
#define ITEM_LINK 10

// Write the name of something in a folder. 0 if there is nothing at this position, and -1
// at the end.
static int get_item(const struct Place* place, uint64_t position, struct Text* name) {
    if (position < 2) {
        text_add(name, position == 0 ? "." : "..");
        return ITEM_FOLDER;
    }
    position -= 2;

    if (place->task != NULL && place->file >= 0) { // open files
        if (position < LINUX_FILES && place->task->linux_program->numbers[position] != NULL) {
            text_add_number(name, position);
            return ITEM_LINK;
        }
        return position < LINUX_FILES ? 0 : -1;
    }
    if (place->task != NULL) {
        if (position >= (uint64_t) NUM_PROGRAM_FILES) {
            return -1;
        }
        const struct ProgramFile* file = &program_files[position];
        if (file->write == NULL && place->task->linux_program == NULL) {
            return 0;
        }
        text_add(name, file->name);
        return file->is_folder ? ITEM_FOLDER : file->write != NULL ? ITEM_FILE : ITEM_LINK;
    }

    if (position < (uint64_t) NUM_SYSTEM_FILES) {
        size_t length;
        const char* child = get_child(place->folder, position, &length);

        if (child == NULL) {
            return 0;
        }
        text_add_data(name, child, length);
        return child[length] == '/' ? ITEM_FOLDER : ITEM_FILE;
    }
    position -= NUM_SYSTEM_FILES;
    if (place->folder[0] != '\0' || position >= MAX_TASKS) {
        return -1;
    }
    if (position == 0) {
        text_add(name, "self");
        return ITEM_LINK;
    }
    if (!proc_is_shown(tasks_get(position))) {
        return 0;
    }
    text_add_number(name, position);
    return ITEM_FOLDER;
}

static uint64_t get_file_number(const char* name) {
    uint64_t number = 14695981039346656037u;

    for (; *name != '\0'; name++) {
        number = (number ^ (uint8_t) *name) * 1099511628211u;
    }
    return number >> 8 | 1;
}

int64_t linux_proc_list(struct LinuxFile* file, uint64_t address, uint64_t size) {
    struct Place place = find_place(file->text);
    uint64_t used = 0;

    if (place.kind != PROC_FOLDER) {
        return LINUX_NOT_FOUND;
    }
    while (true) {
        struct Text name = { 0 };
        int type = get_item(&place, file->position, &name);

        if (type < 0) {
            return used;
        }
        if (type > 0) {
            text_add_data(&name, "", 1);
            bool is_done = name.data != NULL && linux_add_item(address, size, &used, get_file_number(name.data), file->position + 1, type, name.data);
            memory_free(name.data);
            if (!is_done) {
                return used > 0 ? (int64_t) used : LINUX_BAD_VALUE;
            }
        }
        file->position++;
    }
}

int64_t linux_proc_get_info(const char* name, uint64_t address) {
    static const uint32_t modes[] = { 0, 0040555, 0100444, 0120777 };
    struct Place place = find_place(name);

    return place.kind == PROC_NOTHING ? LINUX_NOT_FOUND : linux_give_proc_info(address, modes[place.kind], get_file_number(name));
}
