#include "linux/plan.h"
#include "linux/put.h"
#include "linux/setup.h"
#include "linux/sources.h"
#include "computer.h"
#include "files.h"
#include "start.h"
#include "words.h"

// Installs programs from Debian. See docs/linux-packages.md.

#define MAX_COLUMNS 78
#define SYSTEM_NEEDED 17 // older ones don't look for programs in /usr/bin

static struct Text get_text(const char* text) {
    return (struct Text) { text, strlen(text) };
}

static bool is_yes(const char* question) {
    char answer[16] = "";

    print(question);
    print(" y/n ");
    return read_input(answer, sizeof(answer)) > 0 && (answer[0] == 'y' || answer[0] == 'Y');
}

// Show names next to each other. NULL to end the line.
static void show_name(const struct Text* name) {
    static size_t column = 0;

    if (name == NULL || (column > 0 && column + 1 + name->size > MAX_COLUMNS)) {
        print("\n");
        column = 0;
    }
    if (name != NULL) {
        print(column > 0 ? " " : "");
        print_text(*name);
        column += name->size + (column > 0);
    }
}

static bool is_asked(struct Text name, char** names, int count) {
    for (int i = 0; i < count; i++) {
        if (text_is(name, names[i])) {
            return true;
        }
    }
    return false;
}

// A path like "/lib" is on the drive that the person is looking at, which can be another.
static bool is_right_drive() {
    char here[PATH_SIZE], home[PATH_SIZE];
    size_t size = 0;

    if (!full_path("/", here) || !full_path(NULL, home)) {
        return false;
    }
    while (home[size] != ':' && home[size] != '\0') {
        size++;
    }
    if (memcmp(here, home, size + 1) == 0) {
        return true;
    }
    home[size] = '\0';
    print("Programs belong on your own drive. Type this first: cd ");
    print(home);
    print(":/\n");
    return false;
}

static bool is_system_new() {
    static struct ComputerDetails computer;

    if (computer_details(&computer) && computer.version_number >= SYSTEM_NEEDED) {
        return true;
    }
    print("This needs Folf-OS 2.6 or newer. Type this first: update\n");
    return false;
}

static bool prepare(bool needs_lists) {
    int64_t result = 0;

    if (!is_right_drive()) {
        return false;
    }
    if (needs_lists) {
        if (!is_system_new()) {
            return false;
        }
        folder_make("/lib"); // the next one shows problems
        result = folder_make(INSTALLED_FOLDER);
        result = result == PROBLEM_EXISTS ? 0 : result;
    }
    if (result >= 0) {
        result = installed_load();
    }
    if (result < 0) {
        print_problem(INSTALLED_FOLDER, result);
        return false;
    }
    return !needs_lists || (put_move_programs() && plan_renew_needs() && sources_load());
}

// ---- Installing ----

static bool show_plan(char** names, int count) {
    uint64_t size = 0;
    uint64_t disk_size = 0;
    int num_steps = 0;
    bool has_more = false;
    char text[200] = "";

    for (const struct Step* step = plan_first; step != NULL; step = step->next) {
        show_name(&step->package->name);
        size += step->package->size;
        disk_size += step->package->disk_size;
        num_steps++;
        has_more = has_more || !is_asked(step->package->name, names, count);
    }
    show_name(NULL);
    add_number(text, sizeof(text), num_steps);
    add_text(text, sizeof(text), num_steps == 1 ? " package, " : " packages, ");
    add_size(text, sizeof(text), size);
    add_text(text, sizeof(text), " to download, up to ");
    add_size(text, sizeof(text), disk_size);
    add_text(text, sizeof(text), " on the disk\n");
    print(text);
    return !has_more || is_yes("Install?");
}

static int install_plan(char** names, int count) {
    static struct Buffer deb;
    int num_steps = 0;
    int number = 0;

    if (!show_plan(names, count)) {
        return 1;
    }
    for (const struct Step* step = plan_first; step != NULL; step = step->next) {
        put_expect(step->package);
        num_steps++;
    }
    for (const struct Step* step = plan_first; step != NULL; step = step->next) {
        char text[40] = "";

        add_number(text, sizeof(text), ++number);
        add_text(text, sizeof(text), "/");
        add_number(text, sizeof(text), num_steps);
        add_text(text, sizeof(text), " ");
        print(text);
        print_text(step->package->name);
        print("\n");
        if (!sources_get(step->package, &deb) || !put_package(step->package, &deb, plan_needs(step->package), is_asked(step->package->name, names, count))) {
            print("Stopped. What was installed before this stays.\n");
            return 1;
        }
    }
    if (!put_finish()) {
        return 1;
    }
    setup_run();
    print("Done.\n");
    return 0;
}

static int install(char** names, int count) {
    if (!prepare(true)) {
        return 1;
    }
    for (int i = 0; i < count; i++) {
        struct Package* package = list_find(get_text(names[i]));
        struct Installed* installed = installed_find(get_text(names[i]));

        if (package == NULL) {
            print("Debian has no package with the name ");
            print(names[i]);
            print(".\n");
            return 1;
        }
        if (installed != NULL && installed->is_finished && compare_versions(package->version, installed->version) <= 0) {
            print(names[i]);
            print(" is already installed.\n");
            if (!installed->is_asked) {
                installed->is_asked = true; // so that it stays if the others are removed
                installed_save(installed);
            }
            continue;
        }
        if (!plan_add(package)) {
            return 1;
        }
    }
    if (!plan_add_missing()) {
        return 1;
    }
    if (plan_first == NULL) {
        setup_run(); // in case it was stopped there
        return 0;
    }
    return install_plan(names, count);
}

static int update() {
    if (!prepare(true) || !plan_add_updates() || !plan_add_missing()) {
        return 1;
    }
    if (plan_first == NULL) {
        setup_run();
        print("Everything is up to date.\n");
        return 0;
    }
    return install_plan(NULL, 0);
}

// ---- Removing ----

static void mark(struct Installed* installed) {
    struct Text rest = installed->needs;
    struct Text name;

    installed->is_marked = true;
    while (text_next(&rest, ' ', &name)) {
        struct Installed* other = installed_find(name);

        if (other != NULL && !other->is_marked) {
            mark(other);
        }
    }
}

static int remove_packages(char** names, int count) {
    int num_removed = 0;

    if (!prepare(false)) {
        return 1;
    }
    for (int i = 0; i < count; i++) {
        struct Installed* installed = installed_find(get_text(names[i]));

        if (installed == NULL) {
            print(names[i]);
            print(" isn't installed.\n");
            return 1;
        }
        installed->is_asked = false;
    }
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (installed->is_asked && !installed->is_marked) {
            mark(installed);
        }
    }

    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (!installed->is_marked) {
            show_name(&installed->name);
            num_removed++;
        }
    }
    if (num_removed > 0) {
        show_name(NULL);
    }
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (installed->is_marked && is_asked(installed->name, names, count)) {
            print_text(installed->name);
            print(" stays, because another package needs it.\n");
            installed_save(installed);
        }
    }
    if (num_removed == 0) {
        return 0;
    }
    if (num_removed > count && !is_yes("Nothing else needs these. Remove?")) {
        return 1;
    }
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        if (!installed->is_marked) {
            setup_note(installed);
        }
    }
    setup_clean();
    for (struct Installed* installed = installed_first; installed != NULL;) {
        struct Installed* next = installed->next;

        if (!installed->is_marked && !put_remove(installed)) {
            return 1;
        }
        installed = next;
    }
    setup_run();
    print("Done.\n");
    return 0;
}

static int show_list() {
    if (!prepare(false)) {
        return 1;
    }
    if (installed_first == NULL) {
        print("Nothing is installed.\n");
    }
    for (const struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        print_text(installed->name);
        print(" ");
        print_text(installed->version);
        print(!installed->is_finished ? " (not finished)\n" : installed->is_asked ? "\n" : " (needed by others)\n");
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[1], "install") == 0) {
        return install(argv + 2, argc - 2);
    }
    if (argc > 2 && strcmp(argv[1], "remove") == 0) {
        return remove_packages(argv + 2, argc - 2);
    }
    if (argc == 2 && strcmp(argv[1], "update") == 0) {
        return update();
    }
    if (argc == 2 && strcmp(argv[1], "list") == 0) {
        return show_list();
    }
    print("Programs from Debian\n\n"
        "linux install nano  install a program\n"
        "linux remove nano   remove it, and what only it needed\n"
        "linux update        update everything\n"
        "linux list          show what is installed\n");
    return 1;
}
