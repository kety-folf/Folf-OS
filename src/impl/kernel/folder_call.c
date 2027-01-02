#include "folder_call.h"
#include "drives.h"
#include "fat.h"
#include "labels.h"
#include "location.h"
#include "open_files.h"
#include "permissions.h"
#include "shared_files.h"
#include "string.h"
#include "tasks.h"
#include "user_memory.h"

#include <stdbool.h>

#define CLUSTERS_PER_TURN 8192

// Programs only have room for 32 bits.
static uint32_t limit_size(uint64_t size) {
    return size < UINT32_MAX ? size : UINT32_MAX;
}

static void fill(struct FolderItem* item, const char* name, uint32_t size, bool is_folder) {
    memset(item->name, 0, sizeof(item->name));
    memcpy(item->name, name, strlen(name)); // names of files are shorter
    item->size = size;
    item->is_folder = is_folder;
}

// For a link, get the size and date of what it leads to. Returns what to add to is_read_only.
static uint32_t look_through(const struct Location* folder, struct FatEntry* entry) {
    struct FatEntry target;

    if (!entry->is_link) {
        return 0;
    }
    entry->size = 0;
    if (labels_follow(folder, entry, &target) != FAT_OK) {
        return FOLDER_LINK;
    }
    entry->changed = target.changed;
    entry->is_read_only = target.is_read_only;
    entry->size = target.size;
    return target.is_folder ? FOLDER_LINK | FOLDER_LINK_TO_FOLDER : FOLDER_LINK;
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
    look_through(&location, &entry);
    fill(item, entry.name, limit_size(entry.size), entry.is_folder);
    return 1;
}

// Find what a program means. Nothing below is done with the top of a drive.
static int64_t find(uint64_t address, struct Location* location, enum Access access) {
    char path[PATH_SIZE];

    if (!user_memory_copy_text(address, path, sizeof(path))) {
        return PROBLEM_BAD_ADDRESS;
    }
    // what changes names is about a link itself
    if ((access == ACCESS_NAME ? location_find_name(path, location) : location_find(path, location)) != NULL) {
        return PROBLEM_BAD_PATH;
    }
    return -(int64_t) permissions_check(location, access);
}

static int64_t find_entry(const struct Location* location, struct FatEntry* entry) {
    return -(int64_t) fat_find(&location->drive->volume, location->path, entry);
}

int64_t folder_call_size(uint64_t path_address) {
    struct Location location;
    struct FatEntry entry;
    int64_t result = find(path_address, &location, ACCESS_SEE);

    if (result == 0) {
        result = find_entry(&location, &entry);
    }
    if (result == 0 && entry.is_folder) {
        result = -FAT_IS_A_FOLDER;
    }
    return result != 0 ? result : (int64_t) entry.size;
}

int64_t folder_call_read(uint64_t path_address, uint64_t next_address, uint64_t items_address) {
    struct FolderDetails* items = (struct FolderDetails*) items_address;
    uint32_t* next = (uint32_t*) next_address;
    struct Location location;
    struct FatEntry entry;
    int count = 0;

    if (!user_memory_check(next_address, sizeof(*next), true)
        || !user_memory_check(items_address, FOLDER_AT_ONCE * sizeof(*items), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    int64_t result = find(path_address, &location, ACCESS_READ);
    if (result == 0) {
        result = find_entry(&location, &entry);
    }
    if (result == 0 && !entry.is_folder) {
        result = -FAT_NOT_A_FOLDER;
    }
    if (result != 0) {
        return result;
    }

    FatPlace folder = entry.cluster;
    uint32_t index = *next;
    while (count < FOLDER_AT_ONCE) {
        enum FatResult found = fat_next_entry(&location.drive->volume, folder, &index, &entry);

        if (found == FAT_NOT_FOUND) {
            break;
        }
        if (found != FAT_OK) {
            return -(int64_t) found;
        }
        uint32_t link = look_through(&location, &entry);
        struct FolderDetails* item = &items[count++];
        memset(item, 0, sizeof(*item)); // nothing of the kernel may be left in it
        memcpy(item->name, entry.name, strlen(entry.name));
        item->size = limit_size(entry.size);
        item->date = entry.changed;
        item->is_folder = entry.is_folder;
        item->is_read_only = entry.is_read_only | link;
    }
    *next = index;
    return count;
}

int64_t folder_call_drive(uint64_t number, uint64_t address) {
    struct DriveDetails* details = (struct DriveDetails*) address;
    struct Location home;

    if (!user_memory_check(address, sizeof(*details), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (number >= (uint64_t) drives_count()) {
        return 0;
    }
    const struct Drive* drive = drives_get(number);
    const struct FatVolume* volume = &drive->volume;

    folder_find_home(&home);
    memset(details, 0, sizeof(*details));
    memcpy(details->name, drive->name, strlen(drive->name));
    memcpy(details->device, volume->device->name, strlen(volume->device->name));
    details->megabytes = (uint64_t) volume->num_clusters * volume->sectors_per_cluster / (1024 * 1024 / SECTOR_SIZE);
    details->is_yours = home.drive == drive;
    return 1;
}

int64_t folder_call_free(uint64_t number) {
    uint32_t cluster = 2;
    uint32_t num_free = 0;

    struct FatVolume* volume = number < (uint64_t) drives_count() ? &drives_get(number)->volume : NULL;

    while (volume != NULL && !tasks_current()->is_stop_wanted) {
        enum FatResult result = fat_count_free(volume, &cluster, CLUSTERS_PER_TURN, &num_free);

        if (result != FAT_OK) {
            return -(int64_t) result;
        }
        if (cluster == 0) {
            return (int64_t) num_free * volume->sectors_per_cluster * SECTOR_SIZE;
        }
        tasks_yield();
    }
    return PROBLEM_BAD_PATH;
}

int64_t folder_call_make(uint64_t path_address) {
    struct Location location;
    int64_t result = find(path_address, &location, ACCESS_NAME);

    return result != 0 ? result : -(int64_t) fat_make_folder(&location.drive->volume, location.path);
}

int64_t folder_call_remove(uint64_t path_address) {
    struct Location location;
    struct FatEntry entry;
    int64_t result = find(path_address, &location, ACCESS_NAME);

    if (result == 0) {
        result = find_entry(&location, &entry);
    }
    if (result != 0) {
        return result;
    }
    if (!entry.is_folder && open_files_is_used(&location, &entry)) {
        return PROBLEM_IN_USE;
    }
    return -(int64_t) fat_remove(&location.drive->volume, &entry);
}

int64_t folder_call_rename(uint64_t from_address, uint64_t to_address) {
    struct Location from, to, parent;
    struct FatEntry entry, other;
    int64_t result = find(from_address, &from, ACCESS_NAME);

    if (result == 0) {
        result = find(to_address, &to, ACCESS_NAME);
    }
    if (result == 0) {
        result = find_entry(&from, &entry);
    }
    if (result != 0) {
        return result;
    }
    if (strcmp(from.path, "/") == 0 || strcmp(to.path, "/") == 0) {
        return PROBLEM_BAD_PATH;
    }
    if (from.drive != to.drive) {
        return PROBLEM_OTHER_PLACE;
    }

    // only other capital letters is fine
    result = find_entry(&to, &other);
    if (result == 0 && !fat_is_same_name(&other, &entry)) {
        return -FAT_EXISTS;
    }
    if (result != 0 && result != -FAT_NOT_FOUND) {
        return result;
    }

    // a folder knows what it is in, so moving it takes more than another name
    parent = to;
    location_add(parent.path, "..", 2);
    result = find_entry(&parent, &other);
    if (result != 0) {
        return result;
    }
    if (entry.is_folder && !fat_is_in(&other, &entry)) {
        return PROBLEM_OTHER_PLACE;
    }
    if (!entry.is_folder && open_files_is_used(&from, &entry)) {
        return PROBLEM_IN_USE;
    }
    return -(int64_t) shared_files_rename(from.drive, &entry, to.path, NULL);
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
