#include "command_line.h"
#include "open_files.h"
#include "permissions.h"
#include "print.h"
#include "services.h"
#include "string.h"
#include "user_memory.h"

#define LOG_SHOWN 1500 // bytes at the end

// How programs ask for something
struct ServiceRequest {
    uint32_t action;
    char name[SERVICE_NAME_SIZE];
    char line[SERVICE_LINE_SIZE];
    char problem[SERVICE_MESSAGE_SIZE]; // for the answer
};

// ---- The command line ----

static const char* const states[] = { "stopped", "waiting", "running", "stopping", "failed" };

static void print_wide(const char* text, size_t width) {
    print_str(text);
    for (size_t length = strlen(text); length < width; length++) {
        print_char(' ');
    }
}

static void print_list() {
    struct ServiceInfo info;
    int count = 0;

    services_do(SERVICE_LOOK, "", "");
    for (; services_get(count, &info); count++) {
        print_wide(info.name, 14);
        print_wide(states[info.state], 10);
        print_wide(info.starts_at_boot ? "on" : "off", 5);
        if (info.restarts > 0) {
            print_str("restarted ");
            print_number(info.restarts);
            print_str("x  ");
        }
        print_str(info.message);
        print_newline();
    }
    if (count == 0) {
        print_str("There are no services. To add one:\nservice add <name> <program and its arguments>\n");
    }
}

static const char* print_log(const char* name) {
    struct Location location = { .drive = permissions_installed_drive(), .path = "/boot/services" };
    char file_name[SERVICE_NAME_SIZE + 4];
    struct FatEntry entry;
    struct FatFile file;
    uint64_t position = 0;
    bool is_shown;

    if (!service_file_is_name(name)) {
        return "there is no service with that name";
    }
    memcpy(file_name, name, strlen(name));
    memcpy(file_name + strlen(name), ".log", 5);
    location_add(location.path, file_name, strlen(file_name));
    enum FatResult result = fat_find(&location.drive->volume, location.path, &entry);
    if (result != FAT_OK) {
        return result == FAT_NOT_FOUND ? "it has printed nothing yet" : fat_error(result);
    }
    fat_open(&location.drive->volume, &entry, &file);
    is_shown = entry.size <= LOG_SHOWN;
    while (position < entry.size) {
        uint8_t data[SECTOR_SIZE];
        uint32_t length;

        result = fat_read(&file, data, &length);
        if (result != FAT_OK || length == 0) {
            return result != FAT_OK ? fat_error(result) : NULL;
        }
        for (uint32_t i = 0; i < length; i++, position++) {
            char letter = data[i];

            if (is_shown && (letter == '\n' || (letter >= ' ' && letter < 127))) {
                print_char(letter);
            }
            is_shown |= letter == '\n' && entry.size - position <= LOG_SHOWN; // whole lines
        }
    }
    return NULL;
}

static void print_usage() {
    print_str("service                     list them\n");
    print_str("service start <name>        and stop, restart\n");
    print_str("service on <name>           start it with the computer, or not: off\n");
    print_str("service log <name>          what it printed\n");
    print_str("service add <name> <line>   a new one that runs this line\n");
    print_str("service remove <name>\n");
    print_str("Their files are in /boot/services.\n");
}

void command_service(char* what, char* rest) {
    static const struct { const char* word; enum ServiceAction action; } actions[] = {
        { "start", SERVICE_START }, { "stop", SERVICE_STOP }, { "restart", SERVICE_RESTART }, { "on", SERVICE_TURN_ON },
        { "off", SERVICE_TURN_OFF }, { "add", SERVICE_ADD }, { "remove", SERVICE_REMOVE },
    };
    const char* problem = NULL;
    char* name = NULL;
    size_t i = 0;

    if (permissions_is_portable()) {
        print_str("Services need an installed Folf-OS\n");
        return;
    }
    if (what == NULL || same_name(what, "list")) {
        print_list();
        return;
    }
    while (i < sizeof(actions) / sizeof(actions[0]) && !same_name(what, actions[i].word)) {
        i++;
    }
    bool is_log = same_name(what, "log");
    if ((i == sizeof(actions) / sizeof(actions[0]) && !is_log) || rest == NULL || !command_line_next_word(&rest, &name)) {
        print_usage();
        return;
    }
    if (!permissions_is_admin()) {
        problem = "only admins can do that";
    } else if (is_log) {
        problem = print_log(name);
    } else {
        while (*rest == ' ') {
            rest++;
        }
        problem = services_do(actions[i].action, name, rest);
    }
    if (problem != NULL) {
        print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
        print_str(name);
        print_str(": ");
        print_str(problem);
        print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
        print_newline();
    } else if (!is_log && actions[i].action == SERVICE_ADD) {
        print_str("Added. To start it now, type: service start ");
        print_str(name);
        print_newline();
    }
}

// ---- Programs ----

int64_t service_call_get(uint64_t number, uint64_t address, uint64_t size) {
    struct ServiceInfo info;

    if (size > sizeof(info)) {
        return PROBLEM_BAD_CALL; // it is newer than this Folf-OS
    }
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (number == 0 && !permissions_is_portable()) {
        services_do(SERVICE_LOOK, "", "");
    }
    if (number >= MAX_SERVICES || !services_get(number, &info)) {
        return 0;
    }
    memcpy((void*) address, &info, size);
    return 1;
}

int64_t service_call_do(uint64_t address, uint64_t size) {
    struct ServiceRequest request;

    if (size != sizeof(request)) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (permissions_is_portable() || !permissions_is_admin()) {
        return -(int64_t) FAT_NOT_ALLOWED;
    }
    memcpy(&request, (const void*) address, size);
    request.name[sizeof(request.name) - 1] = '\0';
    request.line[sizeof(request.line) - 1] = '\0';
    if (request.action < SERVICE_START || request.action > SERVICE_REMOVE) {
        return PROBLEM_BAD_CALL;
    }

    const char* problem = services_do(request.action, request.name, request.line);
    size_t length = problem != NULL ? strlen(problem) : 0;
    length = length < sizeof(request.problem) ? length : sizeof(request.problem) - 1;
    memset(request.problem, 0, sizeof(request.problem));
    memcpy(request.problem, problem != NULL ? problem : "", length);
    memcpy((void*) address, &request, size);
    return problem == NULL ? 0 : 1;
}
