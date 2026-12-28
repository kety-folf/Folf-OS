#include "download_command.h"
#include "fat.h"
#include "http.h"
#include "keyboard.h"
#include "location.h"
#include "net.h"
#include "permissions.h"
#include "print.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

#define PROGRESS_TIME 250

// The file being downloaded
static struct {
    struct FatFile file;
    uint8_t data[SECTOR_SIZE]; // not written yet
    uint32_t used;
    uint32_t size;
    uint64_t shown_at;
} download;

static void print_problem(const char* name, const char* problem) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(name);
    print_str(": ");
    print_str(problem);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static void print_size(uint32_t size) {
    if (size < 1024) {
        print_number(size);
        print_str(" bytes");
    } else {
        print_number(size / 1024);
        print_str(" KB");
    }
}

static const char* write_data() {
    enum FatResult result = fat_write(&download.file, download.data, download.used);

    download.used = 0;
    return result == FAT_OK ? NULL : fat_error(result);
}

static const char* take(const uint8_t* data, uint32_t length) {
    if (length > UINT32_MAX - download.size) {
        return "the file is too big";
    }
    download.size += length;

    while (length > 0) {
        uint32_t size = SECTOR_SIZE - download.used;
        if (size > length) {
            size = length;
        }

        memcpy(download.data + download.used, data, size);
        download.used += size;
        data += size;
        length -= size;

        if (download.used == SECTOR_SIZE) {
            const char* problem = write_data();
            if (problem != NULL) {
                return problem;
            }
        }
    }

    if (timer_ms() - download.shown_at >= PROGRESS_TIME) {
        download.shown_at = timer_ms();
        print_erase_line();
        print_str("Downloading: ");
        print_size(download.size);
    }
    return NULL;
}

// Find where to save the file. Without a place, use the name in the address.
static const char* find_target(const struct HttpUrl* url, const char* to, struct Location* target) {
    struct FatEntry entry;
    const char* name = url->path;
    size_t length = 0;

    for (const char* c = url->path; *c != '\0' && *c != '?'; c++) {
        length++;
        if (*c == '/') {
            name = c + 1;
            length = 0;
        }
    }
    if (length == 0) {
        name = "index.htm"; // names can have 3 letters after the dot
        length = strlen(name);
    }

    const char* problem = location_find(to != NULL ? to : ".", target);
    if (problem != NULL) {
        return problem;
    }
    if (fat_find(&target->drive->volume, target->path, &entry) == FAT_OK && entry.is_folder
        && !location_add(target->path, name, length)) {
        return "path is too long";
    }

    enum FatResult result = permissions_check(target, ACCESS_WRITE);
    if (result == FAT_OK) {
        result = fat_can_create(&target->drive->volume, target->path);
    }
    return result == FAT_OK ? NULL : fat_error(result);
}

void command_get(char* address, char* to) {
    static struct HttpUrl url;
    static const struct HttpHandlers handlers = { take, keyboard_take_stop_key };
    struct Location target;

    const char* problem = http_read_url(address, &url);
    if (problem != NULL) {
        print_problem(address, problem);
        return;
    }
    problem = find_target(&url, to, &target);
    if (problem != NULL) {
        print_problem(to != NULL ? to : target.path, problem);
        if (to == NULL) {
            print_str("To choose the name yourself, type it after the address\n");
        }
        return;
    }

    print_str("Connecting...");
    keyboard_take_stop_key(); // forget earlier ones
    enum NetResult connected = net_connect();
    if (connected != NET_OK) {
        print_erase_line();
        print_problem("Network", net_error(connected));
        return;
    }

    memset(&download, 0, sizeof(download));
    fat_create(&target.drive->volume, &download.file);
    problem = http_get(&url, &handlers);
    if (problem == NULL && download.used > 0) {
        problem = write_data();
    }
    if (problem == NULL) {
        enum FatResult result = fat_finish(&download.file, target.path);
        problem = result == FAT_OK ? NULL : fat_error(result);
    }

    print_erase_line();
    if (problem != NULL) {
        // nothing is left of a file that isn't complete
        fat_cancel(&download.file);
        print_problem(address, problem);
        return;
    }
    print_str("Saved ");
    print_str(target.path);
    print_str(" (");
    print_size(download.size);
    print_str(")\n");
    if (url.is_secure) {
        print_str("Nobody could read along, but Folf-OS can't check yet who the server really is\n");
    }
}
