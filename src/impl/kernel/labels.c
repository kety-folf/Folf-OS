#include "labels.h"
#include "drives.h"
#include "open_files.h"
#include "permissions.h"
#include "shared_files.h"
#include "string.h"
#include "user_memory.h"

static enum FatResult find(const struct Location* location, struct FatEntry* entry, enum Access access) {
    enum FatResult result = permissions_check(location, access);

    return result == FAT_OK ? fat_find(&location->drive->volume, location->path, entry) : result;
}

enum FatResult labels_make_link(const struct Location* location, const char* target) {
    enum FatResult result = permissions_check(location, ACCESS_NAME);

    return result == FAT_OK ? fat_make_link(&location->drive->volume, location->path, target) : result;
}

enum FatResult labels_add_name(const struct Location* file, const struct Location* location) {
    struct FatEntry entry;
    enum FatResult result = find(file, &entry, ACCESS_SEE);

    if (result == FAT_OK && !entry.has_access) {
        result = FAT_NO_LABELS;
    }
    if (result == FAT_OK && file->drive != location->drive) {
        result = FAT_OTHER_PART;
    }
    // Otherwise somebody could keep a file that its owner wants to get rid of.
    if (result == FAT_OK && !permissions_is_owner(&entry)) {
        result = permissions_check(file, ACCESS_READ);
        result = result == FAT_OK ? permissions_check(file, ACCESS_WRITE) : result;
    }
    if (result == FAT_OK) {
        result = permissions_check(location, ACCESS_NAME);
    }
    return result == FAT_OK ? shared_files_add_name(file->drive, &entry, location->path) : result;
}

enum FatResult labels_set_mode(const struct Location* location, uint32_t mode) {
    struct FatEntry entry;
    enum FatResult result = find(location, &entry, ACCESS_OWN);

    if (result == FAT_OK && (!entry.has_access || entry.is_link)) {
        result = entry.is_link ? FAT_READ_ONLY : FAT_NO_LABELS;
    }
    return result == FAT_OK ? shared_files_set_mode(location->drive, &entry, mode & 07777) : result;
}

enum FatResult labels_set_owner(const struct Location* location, uint32_t user, uint32_t group) {
    struct FatEntry entry;
    enum FatResult result = find(location, &entry, ACCESS_OWN);

    if (result == FAT_OK && !entry.has_access) {
        result = FAT_NO_LABELS;
    }
    if (result == FAT_OK && !permissions_is_portable() && !permissions_is_admin()) {
        bool is_same = user == entry.user && (group == entry.group || group == permissions_user_number());
        result = is_same ? FAT_OK : FAT_NOT_ALLOWED; // only admins can give files away
    }
    return result == FAT_OK ? shared_files_set_owner(location->drive, &entry, user, group) : result;
}

enum FatResult labels_follow(const struct Location* folder, const struct FatEntry* link, struct FatEntry* entry) {
    struct Location old = *location_current();
    struct Location location;

    *location_current() = *folder;
    const char* problem = location_find(link->name, &location);
    *location_current() = old;
    return problem == NULL ? find(&location, entry, ACCESS_SEE) : FAT_NOT_FOUND;
}

// ---- Text ----

void labels_user_text(uint32_t number, char text[USER_TEXT_SIZE]) {
    const struct Account* account = permissions_is_portable() ? NULL : accounts_find_number(number);
    char digits[10];
    int count = 0;

    memset(text, 0, USER_TEXT_SIZE);
    if (number == USER_ROOT || account != NULL) {
        const char* name = number == USER_ROOT ? "root" : account->name;
        memcpy(text, name, strlen(name));
        return;
    }
    do {
        digits[count++] = '0' + number % 10;
        number /= 10;
    } while (number > 0);
    while (count > 0) {
        *text++ = digits[--count];
    }
}

void labels_mode_text(const struct FatEntry* entry, char text[MODE_TEXT_SIZE]) {
    static const char letters[] = "rwxrwxrwx";

    text[0] = entry->is_folder ? 'd' : entry->is_link ? 'l' : '-';
    for (int i = 0; i < 9; i++) {
        text[1 + i] = entry->mode >> (8 - i) & 1 ? letters[i] : '-';
    }
    for (int i = 0; i < 3; i++) { // the special ones are shown instead of the x
        if (entry->mode >> (11 - i) & 1) {
            char letter = i == 2 ? 't' : 's';
            text[3 + 3 * i] = text[3 + 3 * i] == 'x' ? letter : letter - 'a' + 'A';
        }
    }
    text[10] = '\0';
}

// ---- Calls of programs ----

static int64_t find_name(uint64_t address, struct Location* location) {
    char path[PATH_SIZE];

    if (!user_memory_copy_text(address, path, sizeof(path))) {
        return PROBLEM_BAD_ADDRESS;
    }
    return location_find_name(path, location) == NULL ? 0 : PROBLEM_BAD_PATH;
}

int64_t labels_call_details(uint64_t path_address, uint64_t address) {
    struct PathDetails details = { 0 };
    struct Location location;
    struct FatEntry entry;
    int64_t result = find_name(path_address, &location);

    if (!user_memory_check(address, sizeof(details), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (result == 0) {
        result = -(int64_t) find(&location, &entry, ACCESS_SEE);
    }
    if (result != 0) {
        return result;
    }
    details.has_access = entry.has_access;
    details.is_link = entry.is_link;
    if (entry.has_access) {
        details.mode = entry.mode;
        details.user = entry.user;
        details.group = entry.group;
        details.names = entry.names;
        labels_user_text(entry.user, details.user_name);
        labels_user_text(entry.group, details.group_name);
    }
    if (entry.is_link) {
        result = -(int64_t) fat_read_link(&location.drive->volume, &entry, details.target);
    }
    memcpy((void*) address, &details, sizeof(details));
    return result;
}

int64_t labels_call_link(uint64_t target_address, uint64_t path_address, uint64_t is_name) {
    struct Location location, file;
    char target[FAT_NAME_SIZE];
    int64_t result = find_name(path_address, &location);

    if (result == 0 && is_name) {
        result = find_name(target_address, &file);
    }
    if (result != 0) {
        return result;
    }
    if (is_name) {
        return -(int64_t) labels_add_name(&file, &location);
    }
    if (!user_memory_copy_text(target_address, target, sizeof(target))) {
        return PROBLEM_BAD_ADDRESS;
    }
    return -(int64_t) labels_make_link(&location, target);
}

int64_t labels_call_change(uint64_t path_address, uint64_t what, uint64_t value) {
    struct Location location;
    struct FatEntry entry;
    int64_t result = find_name(path_address, &location);

    if (what > PATH_GROUP) {
        return PROBLEM_BAD_CALL;
    }
    if (result == 0 && what == PATH_MODE) {
        return -(int64_t) labels_set_mode(&location, value);
    }
    if (result == 0) {
        result = -(int64_t) find(&location, &entry, ACCESS_SEE);
    }
    if (result != 0) {
        return result;
    }
    return -(int64_t) labels_set_owner(&location, what == PATH_USER ? value : entry.user, what == PATH_GROUP ? value : entry.group);
}
