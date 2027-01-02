#include "setup.h"
#include "files.h"
#include "start.h"
#include "words.h"

static const struct SetupStep {
    const char* about;
    const char* folder; // what is in here matters
    const char* program;
    const char* word;
    const char* made; // without this, the step wasn't done yet
    const char* made_around; // it makes more in this folder, everywhere but in the one above
} steps[] = {
    { "file types", "/usr/share/mime/packages", "/usr/bin/update-mime-database", "/usr/share/mime", "/usr/share/mime/mime.cache", "/usr/share/mime" },
    { "settings", "/usr/share/glib-2.0/schemas", "/lib/glib-2.0/glib-compile-schemas", "/usr/share/glib-2.0/schemas", "/usr/share/glib-2.0/schemas/gschemas.compiled", NULL },
    { "pictures", "/lib/gdk-pixbuf-2.0/2.10.0/loaders", "/lib/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders", "--update-cache", "/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache", NULL },
    { "modules", "/lib/gio/modules", "/lib/glib-2.0/gio-querymodules", "/lib/gio/modules", "/lib/gio/modules/giomodule.cache", NULL },
};
#define NUM_STEPS (sizeof(steps) / sizeof(steps[0]))

static bool is_changed[NUM_STEPS];

static bool has_inside(const struct Installed* installed, const char* folder) {
    struct Text rest = installed->paths;
    size_t length = strlen(folder);
    struct Text line;

    while (text_next(&rest, '\n', &line)) {
        if (line.size > length + 1 && memcmp(line.at, folder, length) == 0 && line.at[length] == '/') {
            return true;
        }
    }
    return false;
}

void setup_note(const struct Installed* installed) {
    for (size_t i = 0; i < NUM_STEPS; i++) {
        is_changed[i] = is_changed[i] || has_inside(installed, steps[i].folder) || installed_has_path(installed, steps[i].program);
    }
}

static bool is_there(const char* path) {
    int file = file_open(path);

    if (file >= 0) {
        file_close(file);
    }
    return file >= 0;
}

// Remove everything in a folder, except one.
static void remove_inside(const char* folder, const char* except) {
    struct FolderDetails items[FOLDER_AT_ONCE];
    char path[PATH_SIZE];
    bool was_removed;

    do { // places can change when something is removed, so look again until nothing is left
        uint32_t next = 0;
        int64_t count;

        was_removed = false;
        while ((count = folder_details(folder, &next, items)) > 0) {
            for (int i = 0; i < count; i++) {
                path[0] = '\0';
                add_text(path, sizeof(path), folder);
                add_text(path, sizeof(path), "/");
                add_text(path, sizeof(path), items[i].name);
                if (strcmp(path, except) == 0) {
                    continue;
                }
                if (items[i].is_folder) {
                    remove_inside(path, except);
                }
                was_removed = path_remove(path) >= 0 || was_removed;
            }
        }
    } while (was_removed);
}

void setup_clean() {
    for (size_t i = 0; i < NUM_STEPS; i++) {
        if (!is_changed[i]) {
            continue;
        }
        if (steps[i].made_around != NULL) {
            remove_inside(steps[i].made_around, steps[i].folder);
        }
        path_remove(steps[i].made);
    }
}

static bool is_possible(const struct SetupStep* step) {
    if (installed_find_path(step->program) == NULL || !is_there(step->program)) {
        return false;
    }
    for (const struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (has_inside(installed, step->folder)) {
            return true;
        }
    }
    return false;
}

void setup_run() {
    for (size_t i = 0; i < NUM_STEPS; i++) {
        const struct SetupStep* step = &steps[i];
        char* words[] = { (char*) step->program, (char*) step->word };

        if (!is_possible(step) || (!is_changed[i] && is_there(step->made))) {
            continue;
        }
        print("Preparing ");
        print(step->about);
        print("\n");
        int program = program_start(words, 2);
        if (program < 0) {
            print_problem(step->program, program);
        } else if (program_wait(program) != 0 || !is_there(step->made)) {
            print("That didn't work, so some programs may miss something.\n");
        }
    }
}
