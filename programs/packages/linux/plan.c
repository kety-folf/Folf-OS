#include "plan.h"

struct Step* plan_first = NULL;
static struct Step** plan_end = &plan_first; // where the next one goes
static struct Step* started = NULL; // all of them, also those that still wait for others

// Debian uses these for its setup scripts, which don't run on Folf-OS, or to start it.
static const char* const not_needed[] = {
    "adduser", "base-files", "base-passwd", "bash-completion", "cdebconf", "debconf", "debconf-2.0", "debianutils", "default-logind",
    "default-systemd-sysusers", "dpkg", "dbus", "init-system-helpers", "install-info", "libpam-modules", "libpam-runtime", "libpam-systemd",
    "login", "logind", "logrotate", "lsb-base", "man-db", "mount", "passwd", "sensible-utils", "systemd", "systemd-sysusers", "sysvinit-utils",
    "ucf", "udev",
};

// The small programs that scripts use, such as rm and sed
#define SCRIPT_PROGRAMS "coreutils, findutils, grep, sed"

// Some things come with every Debian, so that no package says that it needs them.
static const char* const also_needed[][2] = {
    { "libtinfo6", "ncurses-base" }, // knows how to draw on the terminal
    { "libc6", "dash" }, // the program "sh", which many others start
    { "git", "less, " SCRIPT_PROGRAMS }, // less shows what is longer than the screen
    { "bash", SCRIPT_PROGRAMS },
    { "make", SCRIPT_PROGRAMS },
};

static bool is_not_needed(struct Text name) {
    for (size_t i = 0; i < sizeof(not_needed) / sizeof(not_needed[0]); i++) {
        if (text_is(name, not_needed[i])) {
            return true;
        }
    }
    return false;
}

static struct Step* find_step(const struct Package* package) {
    for (struct Step* step = started; step != NULL; step = step->next) {
        if (step->package == package) {
            return step;
        }
    }
    return NULL;
}

// Is it there already, or will it be?
static bool is_coming(struct Package* package) {
    struct Installed* installed = installed_find(package->name);

    return find_step(package) != NULL || (installed != NULL && installed->is_finished);
}

// Find what fulfils something like "a (>= 2) | b". Empty if there is nothing yet.
static struct Text find_fulfiller(struct Text needs, bool* is_fulfilled) {
    struct Text part;

    *is_fulfilled = true;
    for (struct Text rest = needs; text_next(&rest, '|', &part);) {
        struct Need need = read_need(part);
        struct Package* package = list_find(need.name);
        struct Installed* installed = installed_find(need.name);
        struct Text version;

        if (is_not_needed(need.name)) {
            return (struct Text) { 0 };
        }
        if (package != NULL && find_step(package) != NULL) {
            if (need_allows(&need, package->version)) {
                return need.name;
            }
        } else if (installed != NULL && installed->is_finished && need_allows(&need, installed->version)) {
            return installed->name;
        }
        for (struct Package* giver = NULL; (giver = list_next_giver(giver, need.name, &version)) != NULL;) {
            if (is_coming(giver) && need_allows(&need, version)) {
                return giver->name;
            }
        }
    }
    *is_fulfilled = false;
    return (struct Text) { 0 };
}

static struct Package* choose(struct Text needs) {
    struct Text part;

    for (struct Text rest = needs; text_next(&rest, '|', &part);) {
        struct Need need = read_need(part);
        struct Package* package = list_find(need.name);
        struct Text version;

        if (package != NULL && need_allows(&need, package->version)) {
            return package;
        }
        for (struct Package* giver = NULL; (giver = list_next_giver(giver, need.name, &version)) != NULL;) {
            if (need_allows(&need, version)) {
                return giver;
            }
        }
    }
    return NULL;
}

static bool add_needs(const struct Package* package, struct Text needs) {
    struct Text part;

    while (text_next(&needs, ',', &part)) {
        bool is_fulfilled;

        find_fulfiller(part, &is_fulfilled);
        if (is_fulfilled) {
            continue;
        }
        struct Package* other = choose(part);
        if (other == NULL) {
            print_text(package->name);
            print(" needs ");
            print_text(text_trim(part));
            print(", which Debian doesn't have.\n");
            return false;
        }
        if (!plan_add(other)) {
            return false;
        }
    }
    return true;
}

static struct Text get_also_needed(struct Text name) {
    for (size_t i = 0; i < sizeof(also_needed) / sizeof(also_needed[0]); i++) {
        if (text_is(name, also_needed[i][0])) {
            return (struct Text) { also_needed[i][1], strlen(also_needed[i][1]) };
        }
    }
    return (struct Text) { 0 };
}

bool plan_add_updates() {
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        struct Package* package = list_find(installed->name);

        if (package != NULL && (!installed->is_finished || compare_versions(package->version, installed->version) > 0) && !plan_add(package)) {
            return false;
        }
    }
    return true;
}

bool plan_add(struct Package* package) {
    if (find_step(package) != NULL) {
        return true;
    }
    // it has to be known before the others, because they may need this one too
    struct Step* start = need_memory(sizeof(struct Step));
    *start = (struct Step) { package, started };
    started = start;

    if (!add_needs(package, package->needs_before) || !add_needs(package, package->needs) || !add_needs(package, get_also_needed(package->name))) {
        return false;
    }

    struct Step* step = need_memory(sizeof(struct Step));
    *step = (struct Step) { package, NULL };
    *plan_end = step;
    plan_end = &step->next;

    struct Installed* installed = installed_find(package->name);
    bool is_update = installed != NULL && installed->is_finished;
    return !is_update || plan_add_updates();
}

static bool has_name(struct Text names, struct Text name) {
    struct Text other;

    while (text_next(&names, ' ', &other)) {
        if (text_same(other, name)) {
            return true;
        }
    }
    return false;
}

bool plan_renew_needs() {
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        struct Text rest = get_also_needed(installed->name);
        struct Buffer names = { 0 };
        struct Text name;

        if (!installed->is_finished) {
            continue; // it gets new ones anyway
        }
        buffer_add(&names, installed->needs);
        while (text_next(&rest, ',', &name)) {
            if (!has_name(installed->needs, text_trim(name))) {
                buffer_add(&names, text_trim(name));
                buffer_add_text(&names, " ");
            }
        }
        if (names.size > installed->needs.size) {
            installed->needs = (struct Text) { names.data, names.size };
            if (installed_save(installed) < 0) {
                print("Can't write in " INSTALLED_FOLDER ".\n");
                return false;
            }
        }
    }
    return true;
}

bool plan_add_missing() {
    for (struct Installed* installed = installed_first; installed != NULL; installed = installed->next) {
        struct Text rest = installed->needs;
        struct Text name;

        while (installed->is_finished && text_next(&rest, ' ', &name)) {
            struct Installed* other = installed_find(name);
            struct Package* package = list_find(name);

            if ((other == NULL || !other->is_finished) && package != NULL && !plan_add(package)) {
                return false;
            }
        }
    }
    return true;
}

struct Text plan_needs(const struct Package* package) {
    struct Text lists[] = { package->needs_before, package->needs, get_also_needed(package->name) };
    struct Buffer names = { 0 };
    struct Text part;

    buffer_make_room(&names, 64);
    for (int i = 0; i < 3; i++) {
        while (text_next(&lists[i], ',', &part)) {
            bool is_fulfilled;
            struct Text name = find_fulfiller(part, &is_fulfilled);

            if (name.size > 0) {
                buffer_add(&names, name);
                buffer_add_text(&names, " ");
            }
        }
    }
    return (struct Text) { names.data, names.size };
}
