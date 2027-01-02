#include "permissions.h"
#include "accounts.h"
#include "string.h"
#include "tasks.h"

static struct Drive* installed_drive = NULL;
static char user[ACCOUNT_NAME_SIZE] = "";
static bool is_admin = false;
static struct Drive* service_drive = NULL;

static const struct Identity* get_identity() {
    const struct Task* task = tasks_current();

    return task != NULL ? task->identity : NULL;
}

void permissions_set_service_drive(struct Drive* drive) {
    service_drive = drive;
}

void permissions_set_user(struct Drive* drive, const char* name, bool admin) {
    installed_drive = drive;
    is_admin = admin;
    memset(user, 0, sizeof(user));
    memcpy(user, name, strlen(name) < sizeof(user) ? strlen(name) : sizeof(user) - 1);
}

const char* permissions_user() {
    return get_identity() != NULL ? get_identity()->name : user;
}

bool permissions_is_admin() {
    return get_identity() != NULL ? get_identity()->is_admin : is_admin;
}

bool permissions_is_portable() {
    return permissions_installed_drive() == NULL;
}

struct Drive* permissions_installed_drive() {
    return get_identity() != NULL ? service_drive : installed_drive;
}

// Get the first two names in a path, and count them all. A file can have a
// second, shorter name (like PROGRA~1), so this looks up the real one.
static enum FatResult get_names(const struct Location* location, char names[2][FAT_NAME_SIZE], int* count) {
    char path[PATH_SIZE] = "";
    struct FatEntry entry;
    size_t position = 0;

    *count = 0;
    names[0][0] = '\0';
    names[1][0] = '\0';
    while (location->path[position] != '\0') {
        size_t start = position + 1; // after the slash
        size_t end = start;

        while (location->path[end] != '\0' && location->path[end] != '/') {
            end++;
        }
        if (end == start) {
            break; // the root folder
        }

        if (*count < 2) {
            memcpy(path, location->path, end);
            path[end] = '\0';

            enum FatResult result = fat_find(&location->drive->volume, path, &entry);
            if (result == FAT_OK) {
                memcpy(names[*count], entry.name, FAT_NAME_SIZE);
            } else if (result == FAT_DAMAGED || result == FAT_DEVICE_ERROR) {
                return result; // can't be sure what it is
            } else {
                memcpy(names[*count], location->path + start, end - start);
                names[*count][end - start] = '\0';
            }
        }
        (*count)++;
        position = end;
    }

    return FAT_OK;
}

// ---- What a drive says about its files ----

#define MAY_READ 4
#define MAY_WRITE 2
#define MAY_ENTER 1 // or run
#define MODE_ONLY_OWN 01000 // in such a folder, people can only remove what belongs to them

static bool allows(const struct FatEntry* entry, int wanted) {
    uint32_t number = permissions_user_number();
    int given = entry->user == number ? entry->mode >> 6 : entry->group == number ? entry->mode >> 3 : entry->mode;

    return !entry->has_access || (given & wanted) == wanted;
}

static bool allows_access(const struct FatEntry* folder, const struct FatEntry* entry, bool is_there, enum Access access) {
    uint32_t number = permissions_user_number();

    if (access == ACCESS_NAME || (access == ACCESS_WRITE && !is_there)) {
        bool is_shared = is_there && folder->has_access && (folder->mode & MODE_ONLY_OWN);

        return allows(folder, MAY_WRITE) && (!is_shared || entry->user == number || folder->user == number);
    }
    if (!is_there) {
        return true; // whoever wants to use it finds out
    }
    switch (access) {
        case ACCESS_READ: return allows(entry, MAY_READ);
        case ACCESS_RUN: return allows(entry, MAY_ENTER) || (!entry->is_folder && allows(entry, MAY_READ)); // only Linux knows what a program is
        case ACCESS_ENTER: return allows(entry, MAY_ENTER);
        case ACCESS_WRITE: return allows(entry, MAY_WRITE);
        case ACCESS_OWN: return !entry->has_access || entry->user == number;
        default: return true;
    }
}

static enum FatResult check_labels(const struct Location* location, enum Access access) {
    struct FatVolume* volume = &location->drive->volume;
    const char* path = location->path;
    struct FatEntry folder, entry;
    char name[FAT_NAME_SIZE];
    bool is_there = true;

    fat_start(volume, &entry);
    folder = entry;
    while (*path == '/' && path[1] != '\0') {
        size_t length = 0;

        path++;
        while (path[length] != '\0' && path[length] != '/') {
            length++;
        }
        if (length >= sizeof(name)) {
            return FAT_BAD_NAME;
        }
        memcpy(name, path, length);
        name[length] = '\0';
        path += length;
        if (!entry.is_folder) {
            return FAT_NOT_A_FOLDER;
        }
        if (!allows(&entry, MAY_ENTER)) {
            return FAT_NOT_ALLOWED;
        }
        folder = entry;
        enum FatResult result = fat_enter(volume, name, &entry);
        if (result == FAT_NOT_FOUND) {
            is_there = false;
            break;
        }
        if (result != FAT_OK) {
            return result;
        }
    }
    if (!is_there && *path != '\0') {
        return FAT_OK; // a folder is missing, and whoever wants to use it finds out
    }
    return allows_access(&folder, &entry, is_there, access) ? FAT_OK : FAT_NOT_ALLOWED;
}

bool permissions_can_enter(const struct FatVolume* volume, const struct FatEntry* folder) {
    return volume->other == NULL || permissions_is_portable() || permissions_is_admin() || allows(folder, MAY_ENTER);
}

bool permissions_is_owner(const struct FatEntry* entry) {
    return permissions_is_portable() || permissions_is_admin() || entry->user == permissions_user_number();
}

uint32_t permissions_user_number() {
    const struct Account* account = accounts_find(permissions_user());

    return permissions_is_portable() ? FIRST_ACCOUNT_NUMBER : account != NULL ? account->number : USER_NOBODY;
}

// What an admin makes belongs to whoever the folder belongs to, which is handy on a drive of
// another computer. Linux programs expect it to belong to who they think they are.
bool permissions_get_owner(uint32_t* user, uint32_t* group) {
    bool is_linux = tasks_current() != NULL && tasks_current()->linux_program != NULL;

    if (permissions_is_portable() || (permissions_is_admin() && !is_linux)) {
        return false;
    }
    *user = permissions_is_admin() ? USER_ROOT : permissions_user_number();
    *group = *user;
    return true;
}

// ---- Both ----

enum FatResult permissions_check(const struct Location* location, enum Access access) {
    char names[2][FAT_NAME_SIZE];
    bool is_looking = access == ACCESS_SEE || access == ACCESS_READ || access == ACCESS_RUN || access == ACCESS_ENTER;
    int count;

    if (permissions_is_portable()) {
        return FAT_OK;
    }
    if (!permissions_is_admin() && location->drive->volume.other != NULL) {
        enum FatResult result = check_labels(location, access);
        if (result != FAT_OK) {
            return result;
        }
    }
    if (location->drive != permissions_installed_drive()) {
        return FAT_OK;
    }

    enum FatResult result = get_names(location, names, &count);
    if (result != FAT_OK) {
        return result;
    }

    if (same_name(names[0], "boot")) {
        bool is_accounts = same_name(names[1], "accounts.a") || same_name(names[1], "accounts.b");
        return permissions_is_admin() && !is_accounts ? FAT_OK : FAT_NOT_ALLOWED;
    }
    if (permissions_is_admin()) {
        return FAT_OK;
    }

    if (same_name(names[0], "swapfile") || same_name(names[0], "swapfile.new")) {
        return access == ACCESS_SEE ? FAT_OK : FAT_NOT_ALLOWED; // it has memory of others
    }
    if (same_name(names[0], "home") && count >= 2) {
        if (!same_name(names[1], permissions_user())) {
            return FAT_NOT_ALLOWED;
        }
        // everything inside it, but the folder itself has to stay
        return count > 2 || is_looking ? FAT_OK : FAT_NOT_ALLOWED;
    }

    return is_looking ? FAT_OK : FAT_NOT_ALLOWED;
}
