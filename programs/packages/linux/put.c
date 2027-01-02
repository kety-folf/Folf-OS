#include "put.h"
#include "files.h"
#include "place.h"
#include "setup.h"
#include "tar.h"
#include "words.h"

#define NOT_THERE -1
#define NOT_A_FOLDER -3
#define IS_A_FOLDER -4
#define NOT_EMPTY -5
#define BAD_NAME -7

// Git has the same big program with 140 names, but only for very old scripts.
#define MANY_LINKS 8
#define BIG_FILE (256 * 1024)

#define NUM_PLACES 131072 // for the names in one package

// The setup scripts of these would add another name for the program.
static const struct Name {
    const char* package;
    const char* path;
    const char* target;
} more_names[] = {
    { "less", "/usr/bin/pager", "/usr/bin/less" },
    { "nano", "/usr/bin/editor", "/usr/bin/nano" },
    { "mawk", "/usr/bin/awk", "/usr/bin/mawk" },
    { "vim-tiny", "/usr/bin/vi", "/usr/bin/vim.tiny" },
};

// A package that isn't finished
struct Work {
    struct Installed* installed;
    struct Text old_paths; // of the version before
    struct Buffer paths;
    bool is_unpacked;
    struct Work* next;
};

struct Link {
    struct Work* work;
    char* path;
    char* target;
    bool is_done;
    struct Link* next;
};

struct Item {
    char* path;
    const char* data;
    size_t size;
    bool is_folder;
};

static struct Work* works = NULL;
static struct Link* links = NULL;
static struct Item* items = NULL;
static int num_items;
static int item_room = 0;

static bool say_problem(const char* path, int64_t problem) {
    print(path);
    print(": ");
    print(problem_name(problem));
    print("\n");
    return false;
}

static char* keep_text(const char* text) {
    size_t size = strlen(text) + 1;
    char* copy = need_memory(size);

    memcpy(copy, text, size);
    return copy;
}

static struct Text get_paths(const struct Work* work) {
    return (struct Text) { work->paths.data, work->paths.size };
}

static void add_to_paths(struct Work* work, const char* path, bool is_folder) {
    buffer_add_text(&work->paths, path);
    buffer_add_text(&work->paths, is_folder ? "/\n" : "\n");
}

// Until it is finished, both the old and the new files belong to it.
static bool save(struct Work* work, bool is_finished) {
    static struct Buffer all;
    struct Installed* installed = work->installed;

    all.size = 0;
    if (!is_finished) {
        buffer_add(&all, work->old_paths);
    }
    buffer_add(&all, get_paths(work));
    installed->paths = (struct Text) { all.data, all.size };
    installed->is_finished = is_finished;
    int64_t result = installed_save(installed);
    installed->paths = get_paths(work);
    return result >= 0 || say_problem(INSTALLED_FOLDER, result);
}

// ---- Looking ----

static bool is_inside(const char* path, const char* folder) {
    size_t length = strlen(folder);

    return strlen(path) > length && memcmp(path, folder, length) == 0 && path[length] == '/';
}

enum Kind { NOTHING, A_FILE, A_FOLDER };

static enum Kind get_kind(const char* path) {
    int file = file_open(path);

    if (file >= 0) {
        file_close(file);
        return A_FILE;
    }
    return file == NOT_THERE || file == NOT_A_FOLDER ? NOTHING : file == IS_A_FOLDER ? A_FOLDER : A_FILE;
}

static bool owns(const struct Work* work, const char* path) {
    struct Installed old = { .paths = work->old_paths };
    struct Installed new = { .paths = get_paths(work) };

    return installed_has_path(&old, path) || installed_has_path(&new, path);
}

enum Place { FREE, LEFT_OUT, TAKEN };

// Never replace something that someone else put there.
static enum Place look_at_place(const struct Work* work, const char* path) {
    if (get_kind(path) == NOTHING || owns(work, path)) {
        return FREE;
    }

    struct Installed* other = installed_find_path(path);
    print(path);
    // On Linux, names with other capital letters are other files. Most are never needed, but
    // without a program, its name would start the one of the other package.
    if (other != NULL && !installed_has_letters(other, path) && !is_inside(path, PROGRAM_FOLDER)) {
        print(" is left out: ");
        print_text(other->name);
        print(" has this name.\n");
        return LEFT_OUT;
    }
    if (other != NULL) {
        print(" is there already, from the package ");
        print_text(other->name);
        print(".\n");
    } else {
        print(" is there already. Remove or rename it first.\n");
    }
    return TAKEN;
}

// Two names can be the same here, but not on Linux. Then only the first one is used.
static bool is_new_name(const char* path, bool should_forget) {
    static uint64_t names[NUM_PLACES];
    uint64_t hash = 14695981039346656037ull;

    if (should_forget) {
        memset(names, 0, sizeof(names));
        return true;
    }
    for (; *path != '\0'; path++) {
        char letter = *path >= 'A' && *path <= 'Z' ? *path + 32 : *path;
        hash = (hash ^ (uint8_t) letter) * 1099511628211ull;
    }
    size_t place = (hash ^ hash >> 32) % NUM_PLACES;
    while (names[place] != 0) {
        if (names[place] == hash) {
            return false;
        }
        place = (place + 1) % NUM_PLACES;
    }
    names[place] = hash;
    return true;
}

// ---- Unpacking ----

static void add_item(const struct TarItem* from, const char* path) {
    if (num_items == item_room) {
        struct Item* old = items;

        item_room = item_room == 0 ? 1024 : item_room * 2;
        items = need_memory(item_room * sizeof(struct Item));
        if (num_items > 0) {
            memcpy(items, old, num_items * sizeof(struct Item));
        }
    }
    items[num_items++] = (struct Item) { keep_text(path), from->data, from->size, from->is_folder };
}

static bool is_top_folder(const char* path) {
    for (size_t i = 1; path[i] != '\0'; i++) {
        if (path[i] == '/') {
            return false;
        }
    }
    return true;
}

static void add_link(struct Work* work, const char* path, const char* target) {
    struct Link* link = need_memory(sizeof(struct Link));

    *link = (struct Link) { work, keep_text(path), keep_text(target), false, links };
    links = link;
    add_to_paths(work, path, false);
}

// Look at everything in the package, before anything on the disk changes.
static bool read_items(struct Work* work, const struct Buffer* tar) {
    static struct TarItem item;
    char path[PATH_SIZE];
    size_t position = 0;
    bool has_programs = false;
    int result;

    num_items = 0;
    is_new_name("", true);
    while ((result = tar_next(tar, &position, &item)) > 0) {
        if (!place_find(item.path, path)) {
            continue;
        }
        if (item.is_folder) {
            add_item(&item, path);
            if (!is_top_folder(path)) {
                add_to_paths(work, path, true);
            }
            continue;
        }
        if (!is_new_name(path, false)) {
            continue;
        }
        if (is_inside(path, PROGRAM_FOLDER) && !has_programs) {
            // the package may only have a folder like /usr/sbin
            const struct TarItem folder = { .is_folder = true };

            add_item(&folder, "/usr");
            add_item(&folder, PROGRAM_FOLDER);
            add_to_paths(work, PROGRAM_FOLDER, true);
            has_programs = true;
        }
        if (num_items > NUM_PLACES / 2) {
            print("It has too many files.\n");
            return false;
        }
        enum Place place = look_at_place(work, path);
        if (place == TAKEN) {
            return false;
        }
        if (place == LEFT_OUT) {
            continue;
        }
        if (item.is_link) {
            add_link(work, path, item.target);
        } else {
            add_item(&item, path);
            add_to_paths(work, path, false);
        }
    }
    for (size_t i = 0; i < sizeof(more_names) / sizeof(more_names[0]); i++) {
        const struct Name* name = &more_names[i];

        if (text_is(work->installed->name, name->package) && place_find(name->path, path) && (get_kind(path) == NOTHING || owns(work, path))) {
            add_link(work, path, name->target);
        }
    }
    if (result < 0) {
        print("The package is damaged.\n");
    }
    return result == 0;
}

static bool write_items() {
    for (int i = 0; i < num_items; i++) {
        const struct Item* item = &items[i];

        if (is_inside(item->path, "/etc") && get_kind(item->path) == A_FILE) {
            continue; // these are settings, so keep what was changed in them
        }
        int64_t result = item->is_folder ? folder_make(item->path) : write_file(item->path, item->data, item->size);

        if (result < 0 && !(item->is_folder && result == PROBLEM_EXISTS) && result != BAD_NAME) {
            return say_problem(item->path, result);
        }
    }
    return true;
}

// ---- Links ----

static bool copy_file(const char* from, const char* to) {
    static struct Buffer data;
    int64_t result = read_file(from, &data);

    if (result >= 0) {
        result = write_file(to, data.data, data.size);
    }
    return result >= 0 || say_problem(to, result);
}

static bool join(char path[PATH_SIZE], const char* folder, const char* name) {
    path[0] = '\0';
    add_text(path, PATH_SIZE, folder);
    add_text(path, PATH_SIZE, "/");
    add_text(path, PATH_SIZE, name);
    return strlen(folder) + strlen(name) + 2 < PATH_SIZE;
}

// First only add the paths, so that they are saved before anything is there.
static bool copy_folder(struct Work* work, const char* from, const char* to, bool is_real) {
    struct FolderDetails found[FOLDER_AT_ONCE];
    char next_from[PATH_SIZE], next_to[PATH_SIZE];
    uint32_t next = 0;
    int64_t count;

    if (is_real) {
        int64_t result = folder_make(to);

        if (result < 0 && result != PROBLEM_EXISTS) {
            return say_problem(to, result);
        }
    } else {
        add_to_paths(work, to, true);
    }
    while ((count = folder_details(from, &next, found)) > 0) {
        for (int i = 0; i < count; i++) {
            if (!join(next_from, from, found[i].name) || !join(next_to, to, found[i].name)) {
                continue;
            }
            if (found[i].is_folder) {
                if (!copy_folder(work, next_from, next_to, is_real)) {
                    return false;
                }
            } else if (is_real) {
                if (owns(work, next_to) && !copy_file(next_from, next_to)) {
                    return false;
                }
            } else {
                enum Place place = look_at_place(work, next_to);

                if (place == TAKEN) {
                    return false;
                }
                if (place == FREE) {
                    add_to_paths(work, next_to, false);
                }
            }
        }
    }
    return count == 0 || say_problem(from, count);
}

static bool has_many_links(const char* target) {
    static char last[TAR_PATH_SIZE]; // the next link is often to the same file
    static bool was_big;
    int count = 0;

    for (const struct Link* link = links; link != NULL; link = link->next) {
        count += strcmp(link->target, target) == 0;
    }
    if (count <= MANY_LINKS) {
        return false;
    }

    if (strcmp(last, target) != 0) {
        static struct Buffer data;
        char path[PATH_SIZE];

        was_big = place_find(target, path) && read_file(path, &data) >= 0 && data.size > BIG_FILE;
        memcpy(last, target, strlen(target) + 1);
    }
    return was_big;
}

// Will there still be a new version of this?
static bool is_expected(const char* path) {
    for (const struct Work* work = works; work != NULL; work = work->next) {
        struct Installed old = { .paths = work->old_paths };

        if (!work->is_unpacked && installed_has_path(&old, path)) {
            return true;
        }
    }
    return false;
}

static bool is_waiting(const char* linux_path) {
    char path[PATH_SIZE];

    if (!place_find(linux_path, path)) {
        return false;
    }
    for (const struct Link* link = links; link != NULL; link = link->next) {
        if (!link->is_done && strcmp(link->path, path) == 0) {
            return true;
        }
    }
    return false;
}

// Make one copy if that is possible now.
static bool follow(struct Link* link) {
    char target[PATH_SIZE];

    if (!place_find(link->target, target) || is_inside(link->path, target) || same_path(link->path, target)) {
        link->is_done = true; // it isn't here, or would contain itself
        return true;
    }
    if (is_waiting(link->target) || is_expected(target)) {
        return true;
    }
    enum Kind kind = get_kind(target);
    if (kind == NOTHING) {
        return true;
    }
    link->is_done = true;
    if (kind == A_FILE) {
        return (!is_inside(link->path, PROGRAM_FOLDER) && has_many_links(link->target)) || copy_file(target, link->path);
    }
    return copy_folder(link->work, target, link->path, false) && save(link->work, false) && copy_folder(link->work, target, link->path, true);
}

static bool follow_links() {
    int last;
    int count = 0;

    do { // some links point to others
        last = count;
        count = 0;
        for (struct Link* link = links; link != NULL; link = link->next) {
            if (!link->is_done && link->work->is_unpacked && !follow(link)) {
                return false;
            }
            count += link->is_done;
        }
    } while (count != last);
    return true;
}

// ---- Removing ----

static bool remove_path(struct Text line) {
    char path[PATH_SIZE];

    if (line.size == 0 || line.size >= PATH_SIZE) {
        return true;
    }
    memcpy(path, line.at, line.size);
    path[line.size] = '\0';
    if (path[line.size - 1] == '/') {
        path[line.size - 1] = '\0';
    }
    int64_t result = path_remove(path);
    return result >= 0 || result == NOT_THERE || result == NOT_A_FOLDER || result == NOT_EMPTY || say_problem(path, result);
}

// Folders are before what is in them, so this starts at the end.
static bool remove_paths(struct Text paths, const struct Installed* except) {
    size_t end = paths.size;
    bool is_fine = true;

    while (end > 0) {
        size_t start = --end;
        char path[PATH_SIZE] = "";

        while (start > 0 && paths.at[start - 1] != '\n') {
            start--;
        }
        if (end - start < PATH_SIZE) {
            memcpy(path, paths.at + start, end - start);
            path[end - start] = '\0';
        }
        if (except == NULL || !installed_has_path(except, path)) {
            is_fine = remove_path((struct Text) { paths.at + start, end - start }) && is_fine;
        }
        end = start;
    }
    return is_fine;
}

bool put_remove(struct Installed* installed) {
    installed->is_finished = false; // in case this stops in the middle
    int64_t result = installed_save(installed);

    if (result >= 0) {
        if (!remove_paths(installed->paths, NULL)) {
            return false;
        }
        result = installed_forget(installed);
    }
    return result >= 0 || say_problem(INSTALLED_FOLDER, result);
}

// ---- From version 1.0 ----

#define OLD_FOLDER "/programs"

static bool get_line(struct Text line, char path[PATH_SIZE]) {
    if (line.size >= PATH_SIZE) {
        return false;
    }
    memcpy(path, line.at, line.size);
    path[line.size] = '\0';
    return true;
}

static bool get_new_place(const char* path, char new_path[PATH_SIZE]) {
    return is_inside(path, OLD_FOLDER) && join(new_path, PROGRAM_FOLDER, path + strlen(OLD_FOLDER "/"));
}

static bool move_programs(struct Installed* installed) {
    struct Buffer paths = { 0 };
    struct Text old_paths = installed->paths;
    struct Text rest = old_paths;
    struct Text line;
    char path[PATH_SIZE], new_path[PATH_SIZE];
    bool has_old = false;

    buffer_add_text(&paths, PROGRAM_FOLDER "/\n");
    while (text_next(&rest, '\n', &line)) {
        if (get_line(line, path) && get_new_place(path, new_path)) {
            // Nobody else may have that one. If this was interrupted, it is its own.
            if (get_kind(new_path) != NOTHING && !installed_has_path(installed, new_path)) {
                print(new_path);
                print(" is there already. Remove or rename it first.\n");
                return false;
            }
            buffer_add_text(&paths, new_path);
            has_old = true;
        } else {
            buffer_add(&paths, line);
        }
        buffer_add_text(&paths, "\n");
    }
    if (!has_old) {
        return true;
    }

    // until all of them are there, it has both places
    struct Text new_paths = { paths.data, paths.size };
    struct Buffer both = { 0 };
    buffer_add(&both, old_paths);
    buffer_add(&both, new_paths);
    installed->paths = (struct Text) { both.data, both.size };
    int64_t result = installed_save(installed);
    folder_make("/usr");
    folder_make(PROGRAM_FOLDER); // moving shows the problems
    for (rest = old_paths; result >= 0 && text_next(&rest, '\n', &line);) {
        if (get_line(line, path) && get_new_place(path, new_path) && get_kind(path) == A_FILE && get_kind(new_path) == NOTHING) {
            result = path_rename(path, new_path);
        }
    }
    if (result >= 0) {
        installed->paths = new_paths;
        result = installed_save(installed);
    }
    return result >= 0 || say_problem(PROGRAM_FOLDER, result);
}

bool put_move_programs() {
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (!move_programs(installed)) {
            return false;
        }
    }
    return true;
}

// ---- Packages ----

static bool finish(struct Work* work) {
    work->installed->paths = get_paths(work);
    if (work->old_paths.size > 0 && !remove_paths(work->old_paths, work->installed)) {
        return false;
    }
    work->old_paths.size = 0;
    setup_note(work->installed);
    return save(work, true);
}

static bool has_links(const struct Work* work) {
    for (const struct Link* link = links; link != NULL; link = link->next) {
        if (link->work == work && !link->is_done) {
            return true;
        }
    }
    return false;
}

static struct Work* get_work(const struct Package* package) {
    struct Installed* installed = installed_find(package->name);

    for (struct Work* work = works; work != NULL; work = work->next) {
        if (work->installed == installed && installed != NULL) {
            return work;
        }
    }
    if (installed == NULL) {
        installed = installed_add(package->name);
    }
    struct Work* work = need_memory(sizeof(struct Work));
    *work = (struct Work) { .installed = installed, .old_paths = installed->paths, .next = works };
    works = work;
    return work;
}

void put_expect(const struct Package* package) {
    if (installed_find(package->name) != NULL) {
        get_work(package);
    }
}

bool put_package(const struct Package* package, const struct Buffer* deb, struct Text needs, bool is_asked) {
    static struct Buffer tar;
    const char* problem = deb_unpack(deb, &tar);

    if (problem != NULL) {
        print(problem);
        print("\n");
        return false;
    }
    struct Work* work = get_work(package);
    struct Installed* installed = work->installed;
    if (!read_items(work, &tar)) {
        return false;
    }
    installed->version = package->version;
    installed->needs = needs;
    installed->is_asked = installed->is_asked || is_asked;
    if (!save(work, false) || !write_items()) {
        return false;
    }
    work->is_unpacked = true;
    if (!follow_links()) {
        return false;
    }
    for (struct Work* other = works; other != NULL; other = other->next) {
        if (other->is_unpacked && !other->installed->is_finished && !has_links(other) && !finish(other)) {
            return false;
        }
    }
    return true;
}

bool put_finish() {
    if (!follow_links()) {
        return false;
    }
    // what is left points to packages that aren't installed
    for (struct Work* work = works; work != NULL; work = work->next) {
        if (work->is_unpacked && !work->installed->is_finished && !finish(work)) {
            return false;
        }
    }
    return true;
}
