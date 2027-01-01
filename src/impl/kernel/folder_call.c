#include "folder_call.h"
#include "drives.h"
#include "fat.h"
#include "location.h"
#include "open_files.h"
#include "permissions.h"
#include "string.h"
#include "user_memory.h"

#include <stdbool.h>

static void fill(struct FolderItem* item, const char* name, uint32_t size, bool is_folder) {
    memset(item->name, 0, sizeof(item->name));
    memcpy(item->name, name, strlen(name)); // names of files are shorter
    item->size = size;
    item->is_folder = is_folder;
}

int64_t folder_call_next(uint64_t path_address, uint64_t item_address) {
    struct FolderItem* item = (struct FolderItem*) item_address;
    struct Location location;
    struct FatEntry entry;
    char path[PATH_SIZE];

    if (!user_memory_copy_text(path_address, path, sizeof(path)) || !user_memory_check(item_address, sizeof(*item), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (path[0] == '\0') {
        if (item->next >= (uint32_t) drives_count()) {
            return 0;
        }
        fill(item, drives_get(item->next++)->name, 0, true);
        return 1;
    }

    if (location_find(path, &location) != NULL) {
        return PROBLEM_BAD_PATH;
    }
    enum FatResult result = permissions_check(&location, ACCESS_READ);
    if (result == FAT_OK) {
        result = fat_find(&location.drive->volume, location.path, &entry);
    }
    if (result == FAT_OK && !entry.is_folder) {
        result = FAT_NOT_A_FOLDER;
    }
    if (result != FAT_OK) {
        return -(int64_t) result;
    }

    uint32_t index = item->next;
    result = fat_next_entry(&location.drive->volume, entry.cluster, &index, &entry);
    if (result == FAT_NOT_FOUND) {
        return 0;
    }
    if (result != FAT_OK) {
        return -(int64_t) result;
    }
    item->next = index;
    fill(item, entry.name, entry.size, entry.is_folder);
    return 1;
}

void folder_find_home(struct Location* location) {
    location->drive = permissions_is_portable() ? drives_get(0) : permissions_installed_drive();
    memcpy(location->path, "/", 2);
    if (!permissions_is_portable()) {
        location_add(location->path, "home", 4);
        location_add(location->path, permissions_user(), strlen(permissions_user()));
    }
}

int64_t folder_call_full_path(uint64_t path_address, uint64_t address, uint64_t size) {
    struct Location location;
    char path[PATH_SIZE];

    if (path_address == 0) {
        folder_find_home(&location);
    } else if (!user_memory_copy_text(path_address, path, sizeof(path))) {
        return PROBLEM_BAD_ADDRESS;
    } else if (location_find(path, &location) != NULL) {
        return PROBLEM_BAD_PATH;
    }

    size_t drive = strlen(location.drive->name);
    size_t length = strlen(location.path) + 1;
    if (drive + 1 + length > size) {
        return PROBLEM_BAD_PATH;
    }
    if (!user_memory_check(address, drive + 1 + length, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy((char*) address, location.drive->name, drive);
    ((char*) address)[drive] = ':';
    memcpy((char*) address + drive + 1, location.path, length);
    return 0;
}
