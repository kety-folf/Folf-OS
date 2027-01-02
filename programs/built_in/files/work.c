#include "work.h"
#include "things.h"
#include "../../lib/folder.h"
#include "../../lib/links.h"

#define BUFFER_SIZE (64 * 1024)
#define SHOW_TIME 100 // ms between showing how far it is
#define MOST_NAMES 1000 // to try for a copy

static struct Progress progress;
static uint64_t shown_time;
static uint8_t buffer[BUFFER_SIZE];

// The places that are worked on now. Folders inside folders use the same ones, and only
// add their names, because there can be many.
static char source[PATH_SIZE];
static char target[PATH_SIZE];

void work_start(const char* what) {
    progress = (struct Progress) { .what = what, .name = "" };
    shown_time = 0;
}

// False if it should stop
static bool go_on() {
    uint64_t now = time_ms();

    if (shown_time != 0 && now - shown_time < SHOW_TIME) {
        return true;
    }
    shown_time = now;
    return work_show_progress(&progress);
}

// Back to the folder that had this length
static void cut(char* path, size_t length) {
    path[length] = '\0';
}

// ---- Everything in a folder ----

// Do something with a file or folder in source. Folders come before what is in them
// (is_after is false), and once more after it.
typedef int64_t (*Action)(bool is_folder, uint64_t size, bool is_after);

static int64_t walk(Action action, bool is_folder, uint64_t size);

static int64_t walk_inside(Action action) {
    struct FolderItem item = { .next = 0 };
    size_t source_length = strlen(source);
    size_t target_length = strlen(target);
    int64_t result;

    while ((result = folder_next(source, &item)) == 1) {
        if (!folder_go(source, item.name) || (target_length > 0 && !folder_go(target, item.name))) {
            cut(source, source_length);
            cut(target, target_length);
            return -54; // too long
        }
        // source has the name already
        int64_t size = item.size == FILE_IS_BIG && !item.is_folder ? file_size(source) : item.size;
        result = size < 0 ? size : walk(action, item.is_folder, size);
        cut(source, source_length);
        cut(target, target_length);
        if (result != 0) {
            return result;
        }
    }
    return result;
}

static int64_t walk(Action action, bool is_folder, uint64_t size) {
    progress.name = path_name(source);
    if (!go_on()) {
        return WORK_STOPPED;
    }

    int64_t result = action(is_folder, size, false);
    if (result == 0 && is_folder) {
        result = walk_inside(action);
        if (result == 0) {
            result = action(true, 0, true);
        }
    }
    return result;
}

static void set_path(char path[PATH_SIZE], const char* from) {
    memcpy(path, from, strlen(from) + 1);
}

// ---- What to do with each ----

static int64_t count_bytes(bool is_folder, uint64_t size, bool is_after) {
    (void) is_folder;
    (void) is_after;
    progress.total += size;
    return 0;
}

static int64_t count_things(bool is_folder, uint64_t size, bool is_after) {
    (void) size;
    progress.total += !is_folder || is_after;
    return 0;
}

static struct Contents* looked_at;

static int64_t look_at(bool is_folder, uint64_t size, bool is_after) {
    if (is_folder) {
        looked_at->folders += is_after;
    } else {
        looked_at->files++;
        looked_at->bytes += size;
    }
    return 0;
}

int64_t work_look(const char* path, struct Contents* contents) {
    set_path(source, path);
    target[0] = '\0';
    looked_at = contents;
    return walk(look_at, true, 0);
}

static int64_t copy_file() {
    int input = file_open(source);
    if (input < 0) {
        return input;
    }
    int output = file_create(target);
    if (output < 0) {
        file_close(input);
        return output;
    }

    int64_t result;
    while ((result = file_read(input, buffer, BUFFER_SIZE)) > 0) {
        int64_t written = file_write(output, buffer, result);

        progress.done += result;
        if (written < 0) {
            result = written;
            break;
        }
        if (!go_on()) {
            result = WORK_STOPPED;
            break;
        }
    }
    file_close(input);

    // A file only exists once it is closed, so half of one has to be removed. After a
    // problem with writing, closing does that by itself.
    int64_t closed = file_close(output);
    if (result != 0) {
        if (closed == 0) {
            file_remove(target);
        }
        return result;
    }
    return closed;
}

// A link becomes a link with the same path, if the other drive can have those. Otherwise what
// it leads to is copied.
static int64_t copy_link(const struct PathDetails* details) {
    int64_t result = link_make(details->target, target);

    return result == PROBLEM_NO_LINKS ? copy_file() : result;
}

static int64_t copy_thing(bool is_folder, uint64_t size, bool is_after) {
    static struct PathDetails details;

    (void) size;
    if (!is_folder && path_details(source, &details) == 0 && details.is_link) {
        return copy_link(&details);
    }
    return is_after ? 0 : is_folder ? folder_make(target) : copy_file();
}

static int64_t remove_thing(bool is_folder, uint64_t size, bool is_after) {
    (void) size;
    if (is_folder && !is_after) {
        return 0;
    }
    progress.done++;
    return path_remove(source);
}

int64_t work_count(const char* path, bool is_folder, bool is_copying) {
    uint64_t size = 0;

    set_path(source, path);
    target[0] = '\0';
    if (!is_folder && is_copying) {
        // the folder knows the size
        static struct FolderDetails items[FOLDER_AT_ONCE];
        char folder[PATH_SIZE];
        uint32_t next = 0;
        int64_t count;

        set_path(folder, path);
        folder_go(folder, "..");
        while ((count = folder_details(folder, &next, items)) > 0) {
            for (int i = 0; i < count; i++) {
                size = same_text(items[i].name, path_name(path)) ? things_size(folder, items[i].name, items[i].size) : size;
            }
        }
    }
    return walk(is_copying ? count_bytes : count_things, is_folder, size);
}

// ---- Copying and moving ----

// "cat (2).png", or "folder (2)". False if that is too long.
static bool set_target(const char* folder, const char* name, bool is_folder, int number) {
    size_t length = strlen(name);
    size_t end = length; // where the number goes

    if (number == 1) {
        set_path(target, folder);
        return folder_go(target, name);
    }
    for (size_t i = length; i > 1 && !is_folder; i--) {
        if (name[i - 1] == '.') {
            end = i - 1;
            break;
        }
    }

    char new_name[PATH_SIZE + 16];
    char digits[8];
    int count = 0;
    memcpy(new_name, name, end);
    size_t used = end;
    memcpy(new_name + used, " (", 2);
    used += 2;
    for (; number > 0; number /= 10) {
        digits[count++] = '0' + number % 10;
    }
    while (count > 0) {
        new_name[used++] = digits[--count];
    }
    new_name[used++] = ')';
    memcpy(new_name + used, name + end, length - end + 1);

    set_path(target, folder);
    return folder_go(target, new_name);
}

// Is a place the same as a folder, or inside it?
static bool is_inside(const char* place, const char* folder) {
    while (*folder != '\0' && small_letter(*place) == small_letter(*folder)) {
        place++;
        folder++;
    }
    return *folder == '\0' && (*place == '\0' || *place == '/');
}

// The path changes while working, so use the one that was given.
static int64_t copy_to_free_name(const char* path, bool is_folder, const char* to) {
    int64_t result = PROBLEM_EXISTS;

    for (int number = 1; result == PROBLEM_EXISTS && number <= MOST_NAMES; number++) {
        set_path(source, path);
        if (!set_target(to, path_name(path), is_folder, number)) {
            return -54;
        }
        result = walk(copy_thing, is_folder, 0);
    }
    return result;
}

int64_t work_copy(const char* path, bool is_folder, const char* to) {
    // otherwise it would also copy the copy
    return is_folder && is_inside(to, path) ? WORK_INSIDE_ITSELF : copy_to_free_name(path, is_folder, to);
}

int64_t work_move(const char* path, bool is_folder, const char* to) {
    int64_t result = PROBLEM_EXISTS;
    char folder[PATH_SIZE];

    if (is_folder && is_inside(to, path)) {
        return WORK_INSIDE_ITSELF;
    }
    set_path(folder, path);
    folder_go(folder, "..");
    if (same_text(folder, to)) {
        return 0; // it is there already
    }
    for (int number = 1; result == PROBLEM_EXISTS && number <= MOST_NAMES; number++) {
        if (!set_target(to, path_name(path), is_folder, number)) {
            return -54;
        }
        result = path_rename(path, target);
    }
    if (result == PROBLEM_OTHER_PLACE) {
        result = copy_to_free_name(path, is_folder, to);
        if (result == 0) {
            result = work_remove(path, is_folder);
        }
    }
    return result;
}

int64_t work_remove(const char* path, bool is_folder) {
    set_path(source, path);
    target[0] = '\0';
    return walk(remove_thing, is_folder, 0);
}
