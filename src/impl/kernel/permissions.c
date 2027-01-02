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

enum FatResult permissions_check(const struct Location* location, enum Access access) {
    char names[2][FAT_NAME_SIZE];
    int count;

    if (permissions_is_portable() || location->drive != permissions_installed_drive()) {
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

    if (same_name(names[0], "home") && count >= 2) {
        if (!same_name(names[1], permissions_user())) {
            return FAT_NOT_ALLOWED;
        }
        // everything inside it, but the folder itself has to stay
        return count > 2 || access == ACCESS_READ ? FAT_OK : FAT_NOT_ALLOWED;
    }

    return access == ACCESS_READ ? FAT_OK : FAT_NOT_ALLOWED;
}
