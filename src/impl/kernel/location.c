#include "location.h"
#include "permissions.h"
#include "string.h"

bool location_add(char path[PATH_SIZE], const char* name, size_t name_length) {
    size_t length = strlen(path);

    if (name_length == 0 || (name_length == 1 && name[0] == '.')) {
        return true;
    }

    if (name_length == 2 && name[0] == '.' && name[1] == '.') {
        while (length > 1 && path[length - 1] != '/') {
            length--;
        }
        if (length > 1) {
            length--; // the slash
        }
        path[length] = '\0';
        return true;
    }

    if (length + 1 + name_length >= PATH_SIZE) {
        return false;
    }
    if (length > 1) {
        path[length++] = '/';
    }
    memcpy(path + length, name, name_length);
    path[length + name_length] = '\0';
    return true;
}

#define MOST_LINKS 40 // in one path, as on Linux

const char location_loop[] = "too many links lead to each other";
const char location_not_found[] = "no such file or folder";
const char location_not_folder[] = "not a folder";
const char location_not_allowed[] = "you don't have permission";
static const char too_long[] = "path is too long";

static size_t part_length(const char* path) {
    size_t length = 0;

    while (path[length] != '\0' && path[length] != '/') {
        length++;
    }
    return length;
}

static bool is_end(const char* path) {
    while (*path == '/') {
        path++;
    }
    return *path == '\0';
}

// Add a path where links can be. What isn't there can still be made, so that is no problem.
static const char* follow(const char* path, struct Location* location, bool keep_last) {
    struct FatVolume* volume = &location->drive->volume;
    char left[2 * PATH_SIZE]; // what we still have to add
    char target[PATH_SIZE + 1];
    struct FatEntry entry;
    struct FatEntry next = { 0 };
    bool is_known = fat_find(volume, location->path, &entry) == FAT_OK;
    bool has_name = false;
    int num_links = 0;

    if (strlen(path) >= sizeof(left)) {
        return too_long;
    }
    memcpy(left, path, strlen(path) + 1);
    path = left;
    while (!is_end(path)) {
        while (*path == '/') {
            path++;
        }
        size_t length = part_length(path);
        const char* rest = path + length;
        bool is_up = length == 2 && path[0] == '.' && path[1] == '.';
        bool is_here = length == 1 && path[0] == '.';
        bool is_found = false;

        if ((is_up || is_here) && has_name && !(is_known && entry.is_folder)) {
            return is_known ? location_not_folder : location_not_found; // "missing/.." is nowhere
        }
        // otherwise a link would tell something about a folder that someone can't look into
        bool is_closed = is_known && entry.is_folder && !permissions_can_enter(volume, &entry);
        if ((is_up || is_here) && has_name && is_closed) {
            return location_not_allowed;
        }
        if (!is_up && !is_here && !is_closed && is_known && length < PATH_SIZE) {
            memcpy(target, path, length);
            target[length] = '\0';
            next = entry;
            is_found = fat_enter(volume, target, &next) == FAT_OK;
        }
        if (is_found && next.is_link && !(keep_last && is_end(rest))) {
            size_t rest_length = strlen(rest) + 1;

            if (++num_links > MOST_LINKS) {
                return location_loop;
            }
            if (fat_read_link(volume, &next, target) != FAT_OK) {
                return "the link is damaged, or its path is too long";
            }
            size_t target_length = strlen(target);
            if (target_length + rest_length > sizeof(left)) {
                return too_long;
            }
            memmove(left + target_length, rest, rest_length);
            memcpy(left, target, target_length);
            path = left;
            if (target[0] == '/') {
                memcpy(location->path, "/", 2);
                fat_start(volume, &entry);
            }
            continue;
        }
        if (!location_add(location->path, path, length)) {
            return too_long;
        }
        if (is_up) {
            is_known = fat_find(volume, location->path, &entry) == FAT_OK;
        } else if (!is_here) {
            is_known = is_found;
            entry = next;
            has_name = true;
        }
        path = rest;
    }
    return NULL;
}

static const char* find(const char* text, struct Location* location, bool keep_last) {
    const char* rest = text;
    size_t colon = 0;

    while (text[colon] != '\0' && text[colon] != ':') {
        colon++;
    }

    *location = *location_current();
    if (text[colon] == ':') {
        char name[8] = { 0 };

        if (colon < sizeof(name)) {
            memcpy(name, text, colon);
        }
        location->drive = drives_find(name);
        if (location->drive == NULL) {
            return "no such drive (type drives to list them)";
        }
        memcpy(location->path, "/", 2);
        rest = text + colon + 1;
    }

    if (*rest == '/') {
        memcpy(location->path, "/", 2);
    }
    if (location->drive->volume.other != NULL) {
        return follow(rest, location, keep_last);
    }

    while (*rest != '\0') {
        size_t length = part_length(rest);

        if (!location_add(location->path, rest, length)) {
            return too_long;
        }
        rest += length;
        if (*rest == '/') {
            rest++;
        }
    }

    return NULL;
}

const char* location_find(const char* text, struct Location* location) {
    return find(text, location, false);
}

const char* location_find_name(const char* text, struct Location* location) {
    return find(text, location, true);
}
