#include "place.h"

static const char* const places[][2] = {
    // the longer ones first
    { "/usr/lib/x86_64-linux-gnu", "/lib" }, { "/lib/x86_64-linux-gnu", "/lib" }, { "/usr/lib64", "/lib" }, { "/lib64", "/lib" },
    { "/usr/share/terminfo", "/lib/terminfo" }, { "/usr/lib/terminfo", "/lib/terminfo" },
    { "/usr/bin", "/programs" }, { "/bin", "/programs" }, { "/usr/sbin", "/programs" }, { "/sbin", "/programs" },
    { "/usr/games", "/programs" },
};

static const char* const unwanted[] = {
    "/usr/share/doc", "/usr/share/doc-base", "/usr/share/man", "/usr/share/info", "/usr/share/locale", "/usr/share/lintian",
    "/usr/share/bash-completion", "/usr/share/zsh", "/usr/share/fish", "/usr/share/bug", "/usr/share/menu", "/usr/lib/systemd", "/lib/systemd",
    // these belong to Folf-OS, or aren't real folders
    "/boot", "/home", "/root", "/dev", "/proc", "/sys", "/run", "/tmp", "/programs", "/lib/debian",
};

static size_t match(const char* path, const char* folder) {
    size_t length = strlen(folder);

    return strlen(path) >= length && memcmp(path, folder, length) == 0 && (path[length] == '\0' || path[length] == '/') ? length : 0;
}

bool place_find(const char* linux_path, char path[PATH_SIZE]) {
    const char* start = "";
    size_t skip = 0;

    for (size_t i = 0; i < sizeof(unwanted) / sizeof(unwanted[0]); i++) {
        if (match(linux_path, unwanted[i]) > 0) {
            return false;
        }
    }
    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]) && skip == 0; i++) {
        skip = match(linux_path, places[i][0]);
        start = skip > 0 ? places[i][1] : "";
    }

    size_t start_size = strlen(start);
    size_t size = strlen(linux_path + skip);
    if (start_size + size == 0 || start_size + size + 1 >= PATH_SIZE) { // room for a slash after it
        return false;
    }
    memcpy(path, start, start_size);
    memcpy(path + start_size, linux_path + skip, size + 1);
    for (size_t i = 0; path[i] != '\0'; i++) {
        bool is_end = path[i + 1] == '/' || path[i + 1] == '\0';

        // a new line would also be wrong in the list of files
        if ((uint8_t) path[i] < ' ' || path[i] == '"' || path[i] == '*' || path[i] == ':' || path[i] == '<' || path[i] == '>' || path[i] == '?'
            || path[i] == '\\' || path[i] == '|' || (is_end && (path[i] == '.' || path[i] == ' '))) {
            return false;
        }
    }
    return true;
}
