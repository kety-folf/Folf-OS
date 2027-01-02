#include "services.h"
#include "clock.h"
#include "command_line.h"
#include "console.h"
#include "net.h"
#include "net_user.h"
#include "pages.h"
#include "permissions.h"
#include "program.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"

#define FOLDER "/boot/services"
#define TEXT_END ".txt"
#define LOG_END ".log"
#define OLD_LOG_END ".old"
#define NEW_END ".new"
#define LOG_MOST (256 * 1024) // then it starts again, and the old one is kept once
#define LOG_ROOM 4096
#define LOG_WAIT 1000 // ms until what was printed is saved

#define TURN 50 // ms between two looks at everything
#define PATIENCE 5000 // ms that one gets to end itself
#define QUICK 10000 // ms. Ending before this counts as a problem.
#define MOST_QUICK 5 // this many in a row
#define NETWORK_WAIT 15000 // ms until the next try

struct Service {
    bool is_used;
    bool is_there; // its file, when they were read last
    bool is_bad; // and the message says why
    char name[SERVICE_NAME_SIZE];
    struct ServiceFile file;
    enum ServiceState state;
    char message[SERVICE_MESSAGE_SIZE];

    struct Identity identity;
    struct Task* task; // the one that was started, or NULL if it has ended
    uint64_t started;
    uint64_t next_start; // when it may start
    uint64_t stop_until;
    bool is_start_wanted; // after it has stopped
    int quick_ends;
    uint32_t restarts;

    struct Stream* output; // what it prints
    char log[LOG_ROOM]; // not saved yet
    size_t log_length;
    bool is_line_open;
    uint64_t log_since;
};

static struct Service* services = NULL; // MAX_SERVICES of them
static struct Drive* drive = NULL;
static struct Task* manager = NULL;
static const struct Identity manager_identity = { .name = "", .is_admin = true };
static bool is_ending = false;
static uint64_t next_network_try = 0;

// What another task wants
static struct {
    volatile bool is_waiting; // for the manager
    bool is_taken; // by the one that asks
    enum ServiceAction action;
    char name[SERVICE_NAME_SIZE];
    char line[SERVICE_LINE_SIZE];
    const char* problem;
} request;

// ---- Texts ----

static void add(char* text, size_t size, const char* more) {
    size_t length = strlen(text);
    size_t count = strlen(more);

    count = count < size - 1 - length ? count : size - 1 - length;
    memcpy(text + length, more, count);
    text[length + count] = '\0';
}

static void add_number(char* text, size_t size, uint64_t number, int digits) {
    char result[21];
    int start = sizeof(result) - 1;

    result[start] = '\0';
    do {
        result[--start] = '0' + number % 10;
        number /= 10;
        digits--;
    } while (number > 0 || digits > 0);
    add(text, size, result + start);
}

static void get_path(const struct Service* service, const char* end, char path[PATH_SIZE]) {
    path[0] = '\0';
    add(path, PATH_SIZE, FOLDER "/");
    add(path, PATH_SIZE, service->name);
    add(path, PATH_SIZE, end);
}

// ---- The logs ----

static void save_log(struct Service* service) {
    struct Location location = { .drive = drive };
    struct Stream* stream;
    struct FatEntry entry;

    if (service->log_length == 0) {
        return;
    }
    get_path(service, LOG_END, location.path);
    if (fat_find(&drive->volume, location.path, &entry) == FAT_OK && entry.size > LOG_MOST) {
        struct FatEntry old;
        char old_path[PATH_SIZE];

        get_path(service, OLD_LOG_END, old_path);
        bool has_old = fat_find(&drive->volume, old_path, &old) == FAT_OK;
        fat_rename(&drive->volume, &entry, old_path, has_old ? &old : NULL);
    }
    if (stream_open(&location, STREAM_ADD, &stream) == NULL) {
        stream_write(stream, (const uint8_t*) service->log, service->log_length, true);
        stream_release(stream);
    }
    service->log_length = 0; // without room on the drive, there is nothing better to do
}

static void log_text(struct Service* service, const char* text, size_t length) {
    if (service->log_length + length > LOG_ROOM) {
        save_log(service);
    }
    if (service->log_length == 0) {
        service->log_since = timer_ms();
    }
    memcpy(service->log + service->log_length, text, length);
    service->log_length += length;
}

static void log_time(struct Service* service) {
    struct ClockDate date;
    char text[32] = "";

    clock_to_date(clock_ms() / 1000, &date);
    add_number(text, sizeof(text), date.year, 4);
    add(text, sizeof(text), "-");
    add_number(text, sizeof(text), date.month, 2);
    add(text, sizeof(text), "-");
    add_number(text, sizeof(text), date.day, 2);
    add(text, sizeof(text), " ");
    add_number(text, sizeof(text), date.hour, 2);
    add(text, sizeof(text), ":");
    add_number(text, sizeof(text), date.minute, 2);
    add(text, sizeof(text), ":");
    add_number(text, sizeof(text), date.second, 2);
    add(text, sizeof(text), " ");
    log_text(service, text, strlen(text));
}

// What the manager itself has to say
static void log_event(struct Service* service, const char* text) {
    if (service->is_line_open) {
        log_text(service, "\n", 1);
        service->is_line_open = false;
    }
    log_time(service);
    log_text(service, "* ", 2);
    log_text(service, text, strlen(text));
    log_text(service, "\n", 1);
}

static void read_output(struct Service* service) {
    char data[1024];
    int64_t length;

    // not forever, if it prints all the time
    for (int i = 0; i < 64 && service->output != NULL; i++) {
        length = stream_read(service->output, (uint8_t*) data, sizeof(data), false);
        if (length <= 0) {
            break;
        }
        for (int64_t start = 0; start < length;) {
            int64_t end = start;

            while (end < length && data[end] != '\n') {
                end++;
            }
            if (!service->is_line_open) {
                log_time(service);
            }
            service->is_line_open = end == length;
            end += end < length;
            log_text(service, data + start, end - start);
            start = end;
        }
    }
    if (service->log_length > 0 && timer_ms() - service->log_since >= LOG_WAIT) {
        save_log(service);
    }
}

// ---- The files ----

static struct Service* find(const char* name) {
    for (int i = 0; i < MAX_SERVICES; i++) {
        if (services[i].is_used && same_name(services[i].name, name)) {
            return &services[i];
        }
    }
    return NULL;
}

// Returns its size, or what is wrong.
static enum FatResult read_text(const struct Service* service, char text[SERVICE_FILE_SIZE], uint32_t* size) {
    char path[PATH_SIZE];
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];

    *size = 0;
    get_path(service, TEXT_END, path);
    enum FatResult result = fat_find(&drive->volume, path, &entry);
    if (result != FAT_OK) {
        return result;
    }
    if (entry.is_folder || entry.size > SERVICE_FILE_SIZE) {
        return FAT_TOO_BIG;
    }
    fat_open(&drive->volume, &entry, &file);
    while (*size < entry.size) {
        uint32_t length;

        result = fat_read(&file, data, &length);
        if (result != FAT_OK || length == 0 || *size + length > SERVICE_FILE_SIZE) {
            return result != FAT_OK ? result : FAT_DAMAGED;
        }
        memcpy(text + *size, data, length);
        *size += length;
    }
    return FAT_OK;
}

static const char* read_file(struct Service* service) {
    char text[SERVICE_FILE_SIZE];
    struct ServiceFile file;
    uint32_t size;
    int line = 0;
    enum FatResult result = read_text(service, text, &size);
    const char* problem = result != FAT_OK ? fat_error(result) : service_file_read(text, size, &file, &line);

    if (problem == NULL) {
        service->file = file;
        if (service->is_bad) {
            service->message[0] = '\0';
        }
        service->is_bad = false;
        return NULL;
    }
    service->file.starts_at_boot = false;
    service->is_bad = true;
    service->message[0] = '\0';
    if (line > 0) {
        add(service->message, SERVICE_MESSAGE_SIZE, "line ");
        add_number(service->message, SERVICE_MESSAGE_SIZE, line, 1);
        add(service->message, SERVICE_MESSAGE_SIZE, ": ");
    }
    add(service->message, SERVICE_MESSAGE_SIZE, problem);
    return service->message;
}

static bool is_idle(const struct Service* service) {
    return service->state == SERVICE_STOPPED || service->state == SERVICE_FAILED;
}

static void forget(struct Service* service) {
    save_log(service);
    service->is_used = false;
}

// Get the name of a service from that of its file. False if it is something else.
static bool get_name(const char* file, char name[SERVICE_NAME_SIZE]) {
    size_t length = strlen(file);
    size_t end = strlen(TEXT_END);

    if (length <= end || length - end >= SERVICE_NAME_SIZE || !same_name(file + length - end, TEXT_END)) {
        return false;
    }
    memcpy(name, file, length - end);
    name[length - end] = '\0';
    return service_file_is_name(name);
}

static struct Service* make(const char* name) {
    for (int i = 0; i < MAX_SERVICES; i++) {
        struct Service* service = &services[i];

        if (!service->is_used) {
            memset(service, 0, sizeof(*service));
            service->is_used = true;
            memcpy(service->name, name, strlen(name) + 1);
            return service;
        }
    }
    return NULL;
}

// Find the files that are there now. What runs isn't changed by that.
static void look() {
    struct FatEntry folder;
    struct FatEntry entry;
    uint32_t index = 0;

    for (int i = 0; i < MAX_SERVICES; i++) {
        services[i].is_there = false;
    }
    if (fat_find(&drive->volume, FOLDER, &folder) == FAT_OK && folder.is_folder) {
        while (fat_next_entry(&drive->volume, folder.cluster, &index, &entry) == FAT_OK) {
            char name[SERVICE_NAME_SIZE];

            if (entry.is_folder || !get_name(entry.name, name)) {
                continue;
            }
            struct Service* service = find(name);
            service = service != NULL ? service : make(name);
            if (service == NULL) {
                break; // there are too many
            }
            service->is_there = true;
            if (is_idle(service)) {
                read_file(service);
            }
        }
    }
    for (int i = 0; i < MAX_SERVICES; i++) {
        if (services[i].is_used && !services[i].is_there && is_idle(&services[i])) {
            forget(&services[i]);
        }
    }
}

// ---- Starting ----

static void set_state(struct Service* service, enum ServiceState state, const char* message) {
    service->state = state;
    service->message[0] = '\0';
    add(service->message, SERVICE_MESSAGE_SIZE, message);
}

static void fail(struct Service* service, const char* message) {
    set_state(service, SERVICE_FAILED, message);
    log_event(service, message);
}

// Everything that the program gets from the current task is set for it, until it has started.
static const char* start_program(struct Service* service, struct Stream* writer) {
    char line[SERVICE_LINE_SIZE];
    char* rest = line;
    char* words[MAX_ARGUMENTS];
    struct ProgramPlan plan = { .words = words, .output = writer };
    const char* problem = NULL;

    memcpy(line, service->file.run, sizeof(line));
    while (plan.count < MAX_ARGUMENTS && command_line_next_word(&rest, &words[plan.count])) {
        plan.count++;
    }
    location_current()->drive = drive;
    memcpy(location_current()->path, "/", 2);
    if (service->file.folder[0] != '\0') {
        struct FatEntry entry;
        struct Location folder;

        if (location_find(service->file.folder, &folder) != NULL || permissions_check(&folder, ACCESS_READ) != FAT_OK
            || fat_find(&drive->volume, folder.path, &entry) != FAT_OK || !entry.is_folder) {
            return "it can't use its folder";
        }
        *location_current() = folder;
    } else if (service->file.user[0] != '\0') {
        memcpy(location_current()->path, "/home", 6);
        location_add(location_current()->path, service->file.user, strlen(service->file.user));
    }
    if (plan.count == 0 || !program_find(words[0], &plan.location)) {
        return "there is no such program, or it may not use it";
    }
    plan.input = stream_make_nothing();
    if (plan.input == NULL) {
        return "not enough memory";
    }
    service->task = program_start(&plan, &problem);
    stream_release(plan.input);
    return problem;
}

static void start(struct Service* service) {
    struct Task* self = tasks_current();
    struct Location folder = *location_current();
    struct Stream* writer;

    if (service->file.user[0] != '\0' && accounts_find(service->file.user) == NULL) {
        fail(service, "there is no such user");
        return;
    }
    stream_release(service->output);
    service->output = NULL;
    if (!stream_make_pipe(&service->output, &writer)) {
        service->output = NULL;
        fail(service, "not enough memory");
        return;
    }
    memset(&service->identity, 0, sizeof(service->identity));
    memcpy(service->identity.name, service->file.user, ACCOUNT_NAME_SIZE);
    service->identity.service = service - services + 1;

    self->identity = &service->identity;
    const char* problem = start_program(service, writer);
    self->identity = &manager_identity;
    *location_current() = folder;
    stream_release(writer);
    if (problem != NULL) {
        service->task = NULL;
        fail(service, problem);
        return;
    }
    service->started = timer_ms();
    set_state(service, SERVICE_RUNNING, "");
    log_event(service, "started");
}

static bool is_running(const char* name) {
    const struct Service* service = find(name);

    return service != NULL && service->state == SERVICE_RUNNING;
}

// Go through the names after which it starts. Returns false at the end.
static bool next_after(const struct Service* service, size_t* position, char name[SERVICE_NAME_SIZE]) {
    const char* text = service->file.after;
    size_t length = 0;

    while (text[*position] == ' ' || text[*position] == '\t') {
        ++*position;
    }
    while (text[*position] != '\0' && text[*position] != ' ' && text[*position] != '\t' && length + 1 < SERVICE_NAME_SIZE) {
        name[length++] = text[(*position)++];
    }
    name[length] = '\0';
    return length > 0;
}

static bool should_stop_connecting() {
    return request.is_waiting;
}

// It is enough if one of them works, like for everything else that uses the network.
static bool has_network() {
    if (net_is_connected()) {
        return true;
    }
    if (timer_ms() >= next_network_try && net_take()) {
        net_set_stop(should_stop_connecting);
        net_connect();
        net_wait_for_ip6();
        net_set_stop(NULL);
        net_release();
        next_network_try = timer_ms() + (request.is_waiting ? 0 : NETWORK_WAIT);
    }
    return net_is_connected();
}

static void try_start(struct Service* service) {
    char name[SERVICE_NAME_SIZE];
    size_t position = 0;

    if (timer_ms() < service->next_start) {
        return;
    }
    while (next_after(service, &position, name)) {
        bool is_network = strcmp(name, "network") == 0;

        if (!is_network && find(name) == NULL) {
            fail(service, "it needs a service that isn't there");
            return;
        }
        if (is_network ? !has_network() : !is_running(name)) {
            service->message[0] = '\0';
            add(service->message, SERVICE_MESSAGE_SIZE, "waits for ");
            add(service->message, SERVICE_MESSAGE_SIZE, name);
            return;
        }
    }
    start(service);
}

// ---- Ending ----

static void send(const struct Service* service, int signal) {
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = tasks_get(i);

        if (task->state != TASK_FREE && task->state != TASK_ENDED && task->program == NULL && task->identity == &service->identity) {
            tasks_interrupt(task, signal);
        }
    }
}

static void begin_stop(struct Service* service) {
    if (service->state == SERVICE_RUNNING) {
        set_state(service, SERVICE_STOPPING, "");
        service->stop_until = timer_ms() + PATIENCE;
        send(service, SIGNAL_TERMINATE);
        send(service, SIGNAL_CONTINUE); // or a paused one would never know
    } else if (service->state != SERVICE_STOPPING) {
        set_state(service, SERVICE_STOPPED, "");
    }
}

static void get_ending(const struct Task* task, char text[SERVICE_MESSAGE_SIZE]) {
    text[0] = '\0';
    if (task->ending == ENDED) {
        add(text, SERVICE_MESSAGE_SIZE, "ended");
        if (task->exit_code != 0) {
            add(text, SERVICE_MESSAGE_SIZE, " with code ");
            add_number(text, SERVICE_MESSAGE_SIZE, task->exit_code & 0xFF, 1);
        }
        return;
    }
    add(text, SERVICE_MESSAGE_SIZE, task->ending == CRASHED ? "crashed" : "stopped");
    if (task->signal != 0) {
        add(text, SERVICE_MESSAGE_SIZE, ", signal ");
        add_number(text, SERVICE_MESSAGE_SIZE, task->signal, 1);
    }
}

// Clean up what has ended. Returns how many tasks are left.
static int collect(struct Service* service) {
    int count = 0;

    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = tasks_get(i);

        if (task->state == TASK_FREE || tasks_program(task)->identity != &service->identity) {
            continue;
        }
        if (task->state != TASK_ENDED || task->parent != NULL || task->program != NULL) {
            count++;
            continue;
        }
        if (task == service->task) {
            char text[SERVICE_MESSAGE_SIZE];

            get_ending(task, text);
            read_output(service);
            log_event(service, text);
            set_state(service, service->state, text);
            service->task = NULL;
        }
        tasks_free(task);
    }
    return count;
}

// Nothing of it runs any more.
static void has_ended(struct Service* service) {
    bool is_quick = timer_ms() - service->started < QUICK;

    read_output(service);
    stream_release(service->output);
    service->output = NULL;
    if (service->state == SERVICE_STOPPING) {
        set_state(service, SERVICE_STOPPED, "");
        if (service->is_start_wanted) {
            service->is_start_wanted = false;
            service->next_start = 0;
            set_state(service, SERVICE_WAITING, "");
        }
        return;
    }
    if (!service->file.is_restarted) {
        service->state = SERVICE_STOPPED; // and the message says how it ended
        return;
    }
    service->quick_ends = is_quick ? service->quick_ends + 1 : 0;
    if (service->quick_ends >= MOST_QUICK) {
        fail(service, "gave up, because it ended too often");
        return;
    }
    service->restarts++;
    service->next_start = timer_ms() + 1000 * (service->quick_ends > 0 ? service->quick_ends : 1);
    service->state = SERVICE_WAITING;
}

// ---- What others ask for ----

// The old file is there until the new one is complete.
static const char* save_text(const struct Service* service, const char* text, uint32_t size) {
    char path[PATH_SIZE];
    char new_path[PATH_SIZE];
    struct FatEntry entry;
    struct FatEntry old;

    get_path(service, TEXT_END, path);
    get_path(service, NEW_END, new_path);
    if (fat_find(&drive->volume, new_path, &entry) == FAT_OK) { // from a time when this was interrupted
        fat_remove(&drive->volume, &entry);
    }
    enum FatResult result = fat_write_whole(&drive->volume, new_path, (const uint8_t*) text, size);
    if (result == FAT_OK) {
        result = fat_find(&drive->volume, new_path, &entry);
    }
    if (result == FAT_OK) {
        bool has_old = fat_find(&drive->volume, path, &old) == FAT_OK;
        result = fat_rename(&drive->volume, &entry, path, has_old ? &old : NULL);
    }
    return result == FAT_OK ? NULL : fat_error(result);
}

static const char* set_start(struct Service* service, bool starts_at_boot) {
    char text[SERVICE_FILE_SIZE];
    char result[SERVICE_FILE_SIZE];
    uint32_t size;
    enum FatResult problem = read_text(service, text, &size);

    if (problem != FAT_OK) {
        return fat_error(problem);
    }
    size = service_file_set_start(text, size, starts_at_boot, result);
    if (size == 0) {
        return "its file is too long";
    }
    service->file.starts_at_boot = starts_at_boot;
    return save_text(service, result, size);
}

static const char* add_service(const char* name, const char* line) {
    static const char start[] = "run ";
    static const char rest[] = "\nrestart yes\nafter network\n";
    char text[sizeof(start) + SERVICE_LINE_SIZE + sizeof(rest)] = "";
    struct FatEntry entry;
    struct ServiceFile file;
    int number;

    if (!service_file_is_name(name)) {
        return "a name has up to 23 letters, digits, - and _";
    }
    if (find(name) != NULL) {
        return "there is one with that name";
    }
    add(text, sizeof(text), start);
    add(text, sizeof(text), line);
    add(text, sizeof(text), rest);
    const char* problem = service_file_read(text, strlen(text), &file, &number);
    if (problem != NULL) {
        return problem;
    }
    if (fat_find(&drive->volume, FOLDER, &entry) == FAT_NOT_FOUND) {
        enum FatResult result = fat_make_folder(&drive->volume, FOLDER);
        if (result != FAT_OK) {
            return fat_error(result);
        }
    }
    struct Service* service = make(name);
    if (service == NULL) {
        return "there are too many services";
    }
    problem = save_text(service, text, strlen(text));
    if (problem != NULL) {
        service->is_used = false;
        return problem;
    }
    service->file = file;
    return NULL;
}

static const char* remove_service(struct Service* service) {
    static const char* const ends[] = { TEXT_END, LOG_END, OLD_LOG_END };

    if (!is_idle(service)) {
        return "stop it first";
    }
    service->log_length = 0;
    for (int i = 0; i < 3; i++) {
        char path[PATH_SIZE];
        struct FatEntry entry;

        get_path(service, ends[i], path);
        if (fat_find(&drive->volume, path, &entry) == FAT_OK) {
            enum FatResult result = fat_remove(&drive->volume, &entry);
            if (result != FAT_OK) {
                return fat_error(result);
            }
        }
    }
    service->is_used = false;
    return NULL;
}

static const char* want_start(struct Service* service) {
    if (service->state == SERVICE_RUNNING || service->state == SERVICE_WAITING) {
        return NULL;
    }
    service->quick_ends = 0;
    service->restarts = 0;
    if (service->state == SERVICE_STOPPING) {
        service->is_start_wanted = true;
        return NULL;
    }
    const char* problem = read_file(service);
    if (problem != NULL) {
        return problem;
    }
    service->next_start = 0;
    set_state(service, SERVICE_WAITING, "");
    try_start(service); // so that it is clear at once if it can't
    return service->state == SERVICE_FAILED ? service->message : NULL;
}

static const char* answer() {
    struct Service* service;

    if (request.action == SERVICE_END_ALL) {
        is_ending = true;
        return NULL;
    }
    look();
    if (request.action == SERVICE_LOOK) {
        return NULL;
    }
    if (request.action == SERVICE_ADD) {
        return add_service(request.name, request.line);
    }
    service = find(request.name);
    if (service == NULL) {
        return "there is no service with that name";
    }
    switch (request.action) {
        case SERVICE_START: return want_start(service);
        case SERVICE_STOP:
            service->is_start_wanted = false;
            begin_stop(service);
            return NULL;
        case SERVICE_RESTART: {
            begin_stop(service);
            const char* problem = want_start(service);
            if (service->state == SERVICE_STOPPING) { // with what its file says by then
                struct ServiceFile old = service->file;
                char message[SERVICE_MESSAGE_SIZE];

                memcpy(message, service->message, sizeof(message));
                if (read_file(service) != NULL) {
                    service->file = old;
                    memcpy(service->message, message, sizeof(message));
                }
            }
            return problem;
        }
        case SERVICE_TURN_ON: return set_start(service, true);
        case SERVICE_TURN_OFF: return set_start(service, false);
        case SERVICE_REMOVE: return remove_service(service);
        default: return "unknown";
    }
}

// ---- The manager ----

// The last ones first: one stops when nothing that started after it runs any more.
static bool is_needed(const struct Service* service) {
    for (int i = 0; i < MAX_SERVICES; i++) {
        const struct Service* other = &services[i];
        char name[SERVICE_NAME_SIZE];
        size_t position = 0;

        if (!other->is_used || other == service || (other->state != SERVICE_RUNNING && other->state != SERVICE_STOPPING)) {
            continue;
        }
        while (next_after(other, &position, name)) {
            if (same_name(name, service->name)) {
                return true;
            }
        }
    }
    return false;
}

static void look_after(struct Service* service) {
    if (service->state == SERVICE_WAITING) {
        if (is_ending) {
            set_state(service, SERVICE_STOPPED, "");
        } else {
            try_start(service);
        }
    } else if (service->state == SERVICE_RUNNING && is_ending && !is_needed(service)) {
        service->is_start_wanted = false;
        begin_stop(service);
    }
    if (service->state == SERVICE_RUNNING || service->state == SERVICE_STOPPING) {
        if (collect(service) == 0) {
            has_ended(service);
        } else if (service->state == SERVICE_STOPPING && timer_ms() > service->stop_until) {
            send(service, SIGNAL_KILL);
        }
    }
    read_output(service);
    if (is_ending) {
        save_log(service);
    }
}

static void run_manager() {
    struct Task* self = tasks_current();

    self->identity = &manager_identity;
    self->folder = (struct Location) { .drive = drive, .path = "/" };
    look();
    for (int i = 0; i < MAX_SERVICES; i++) {
        if (services[i].is_used && services[i].file.starts_at_boot) {
            set_state(&services[i], SERVICE_WAITING, "");
        }
    }
    while (true) {
        if (request.is_waiting) {
            request.problem = answer();
            request.is_waiting = false;
        }
        for (int i = 0; i < MAX_SERVICES; i++) {
            if (services[i].is_used) {
                look_after(&services[i]);
            }
        }
        tasks_rest_for(TURN);
    }
}

void services_begin(struct Drive* installed) {
    uint64_t pages = (MAX_SERVICES * sizeof(struct Service) + PAGE_SIZE - 1) / PAGE_SIZE;
    struct Task* task;

    drive = installed;
    permissions_set_service_drive(installed);
    services = pages_alloc(pages);
    task = services != NULL ? tasks_new() : NULL;
    if (task == NULL) {
        services = NULL;
        return;
    }
    memset(services, 0, pages * PAGE_SIZE);
    memcpy(task->name, "services", sizeof("services"));
    task->is_system = true;
    manager = task;
    tasks_start(task, run_manager);
    task->console = console_background();
}

const char* services_do(enum ServiceAction action, const char* name, const char* line) {
    if (manager == NULL) {
        return "services need an installed Folf-OS";
    }
    if (strlen(name) >= SERVICE_NAME_SIZE || strlen(line) >= SERVICE_LINE_SIZE) {
        return "this is too long";
    }
    while (request.is_taken) {
        timer_rest();
    }
    request.is_taken = true;
    request.action = action;
    memcpy(request.name, name, strlen(name) + 1);
    memcpy(request.line, line, strlen(line) + 1);
    request.is_waiting = true;
    tasks_wake(manager);
    while (request.is_waiting) {
        timer_rest();
    }
    request.is_taken = false;
    return request.problem;
}

void services_end() {
    if (manager == NULL) {
        return;
    }
    services_do(SERVICE_END_ALL, "", "");
    for (int i = 0; i < MAX_SERVICES; i++) {
        while (services[i].is_used && (!is_idle(&services[i]) || services[i].log_length > 0)) {
            timer_rest();
        }
    }
}

static const struct Service* get(int number) {
    // the one that has this many before it
    for (int i = 0; i < MAX_SERVICES && services != NULL; i++) {
        int count = 0;

        for (int other = 0; other < MAX_SERVICES; other++) {
            count += services[other].is_used && strcmp(services[other].name, services[i].name) < 0;
        }
        if (services[i].is_used && count == number) {
            return &services[i];
        }
    }
    return NULL;
}

bool services_get(int number, struct ServiceInfo* info) {
    const struct Service* service = get(number);

    memset(info, 0, sizeof(*info));
    if (service == NULL) {
        return false;
    }
    add(info->name, sizeof(info->name), service->name);
    info->state = service->state;
    info->starts_at_boot = service->file.starts_at_boot;
    info->task = service->task != NULL ? tasks_number(service->task) : 0;
    info->restarts = service->restarts;
    info->time = service->state == SERVICE_RUNNING ? timer_ms() - service->started : 0;
    add(info->message, sizeof(info->message), service->message);
    add(info->run, sizeof(info->run), service->file.run);
    return true;
}
