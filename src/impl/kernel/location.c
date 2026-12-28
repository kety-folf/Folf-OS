#include "location.h"
#include "string.h"

struct Location location_current;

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

const char* location_find(const char* text, struct Location* location) {
    const char* rest = text;
    size_t colon = 0;

    while (text[colon] != '\0' && text[colon] != ':') {
        colon++;
    }

    *location = location_current;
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

    while (*rest != '\0') {
        size_t length = 0;

        while (rest[length] != '\0' && rest[length] != '/') {
            length++;
        }
        if (!location_add(location->path, rest, length)) {
            return "path is too long";
        }
        rest += length;
        if (*rest == '/') {
            rest++;
        }
    }

    return NULL;
}
