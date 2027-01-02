#include "installed.h"
#include "files.h"
#include "words.h"

#define END ".txt"
#define NEW_END ".new" // has to be as long

struct Installed* installed_first = NULL;

static void get_path(struct Text name, const char* ending, char path[PATH_SIZE]) {
    size_t start = strlen(INSTALLED_FOLDER "/");
    size_t size = name.size < PATH_SIZE - start - sizeof(END) ? name.size : PATH_SIZE - start - sizeof(END);

    memcpy(path, INSTALLED_FOLDER "/", start);
    memcpy(path + start, name.at, size);
    memcpy(path + start + size, ending, sizeof(END));
}

static struct Text copy_text(struct Text text) {
    char* copy = need_memory(text.size + 1);

    memcpy(copy, text.at, text.size);
    copy[text.size] = '\0';
    return (struct Text) { copy, text.size };
}

struct Installed* installed_find(struct Text name) {
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (text_same(installed->name, name)) {
            return installed;
        }
    }
    return NULL;
}

struct Installed* installed_add(struct Text name) {
    struct Installed* installed = need_memory(sizeof(struct Installed));

    *installed = (struct Installed) { .name = copy_text(name), .next = installed_first };
    installed_first = installed;
    return installed;
}

static int64_t load(struct Text name, const char* ending) {
    struct Installed* installed = installed_add(name);
    struct Buffer buffer = { 0 };
    struct Text line;
    char path[PATH_SIZE];

    get_path(name, ending, path);
    int64_t result = read_file(path, &buffer);
    if (result < 0) {
        return result;
    }

    struct Text rest = { buffer.data, buffer.size };
    while (text_next(&rest, '\n', &line) && !text_is(line, "files")) {
        struct Text value = line;
        struct Text word;

        if (!text_next(&value, ' ', &word)) {
            continue;
        }
        if (text_is(word, "version")) {
            installed->version = value;
        } else if (text_is(word, "needs")) {
            installed->needs = value;
        } else if (text_is(word, "asked")) {
            installed->is_asked = true;
        } else if (text_is(word, "finished")) {
            installed->is_finished = true;
        }
    }
    installed->paths = rest;
    return 0;
}

// Load all files with this ending. The new ones are only there if the computer was
// switched off while replacing the old one, but they are always complete.
static int64_t load_all(const char* ending) {
    struct FolderDetails items[FOLDER_AT_ONCE];
    uint32_t next = 0;
    int64_t count;

    while ((count = folder_details(INSTALLED_FOLDER, &next, items)) > 0) {
        for (int i = 0; i < count; i++) {
            size_t length = strlen(items[i].name);
            size_t end = strlen(ending);
            struct Text name = { items[i].name, length > end ? length - end : 0 };

            if (name.size > 0 && memcmp(items[i].name + name.size, ending, end) == 0 && installed_find(name) == NULL) {
                int64_t result = load(name, ending);

                if (result < 0) {
                    return result;
                }
            }
        }
    }
    return 0; // without the folder, nothing was installed
}

int64_t installed_load() {
    int64_t result = load_all(END);

    return result < 0 ? result : load_all(NEW_END);
}

int64_t installed_save(const struct Installed* installed) {
    static struct Buffer buffer;
    char path[PATH_SIZE], new_path[PATH_SIZE];

    buffer.size = 0;
    buffer_add_text(&buffer, "version ");
    buffer_add(&buffer, installed->version);
    buffer_add_text(&buffer, installed->is_asked ? "\nasked" : "");
    buffer_add_text(&buffer, installed->is_finished ? "\nfinished" : "");
    buffer_add_text(&buffer, "\nneeds ");
    buffer_add(&buffer, installed->needs);
    buffer_add_text(&buffer, "\nfiles\n");
    buffer_add(&buffer, installed->paths);
    get_path(installed->name, END, path);
    get_path(installed->name, NEW_END, new_path);
    int64_t result = write_file(new_path, buffer.data, buffer.size);
    if (result >= 0) {
        path_remove(path); // it may not be there yet
        result = path_rename(new_path, path);
    }
    return result;
}

int64_t installed_forget(struct Installed* installed) {
    char path[PATH_SIZE];

    for (struct Installed** place = &installed_first; *place != NULL; place = &(*place)->next) {
        if (*place == installed) {
            *place = installed->next;
            break;
        }
    }
    get_path(installed->name, NEW_END, path);
    path_remove(path); // an old one would come back
    get_path(installed->name, END, path);
    return path_remove(path);
}

// The path as the package writes it, or NULL
static const char* find(const struct Installed* installed, const char* path) {
    struct Text rest = installed->paths;
    size_t size = strlen(path);
    struct Text line;
    char other[PATH_SIZE];

    while (text_next(&rest, '\n', &line)) {
        // the last letters differ most often
        if (line.size == size && ((line.at[size - 1] ^ path[size - 1]) & 0x1F) == 0) {
            memcpy(other, line.at, size);
            other[size] = '\0';
            if (same_path(other, path)) {
                return line.at;
            }
        }
    }
    return NULL;
}

bool installed_has_path(const struct Installed* installed, const char* path) {
    return find(installed, path) != NULL;
}

bool installed_has_letters(const struct Installed* installed, const char* path) {
    const char* found = find(installed, path);

    return found != NULL && memcmp(found, path, strlen(path)) == 0;
}

struct Installed* installed_find_path(const char* path) {
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (installed_has_path(installed, path)) {
            return installed;
        }
    }
    return NULL;
}
