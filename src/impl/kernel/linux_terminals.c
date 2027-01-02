#include "linux_calls.h"
#include "console.h"
#include "streams.h"
#include "string.h"
#include "terminals.h"
#include "user_memory.h"

// The terminals of terminals.c, as Linux programs use them. /dev/ptmx makes one, and then
// its normal end is /dev/pts/ with its number.

#define FLAG_BOTH 02
#define FLAG_NOT_MINE 0400 // don't make it the terminal of this program
#define FLAG_CLOSE_ON_START 02000000

static struct LinuxProgram* program() {
    return tasks_program(tasks_current())->linux_program;
}

static int own_number() {
    return tasks_number(tasks_program(tasks_current()));
}

int linux_terminal_number(const char* name) {
    static const char start[] = "/dev/pts/";
    int number = 0;

    if (memcmp(name, start, sizeof(start) - 1) != 0 || name[sizeof(start) - 1] == '\0') {
        return -1;
    }
    for (const char* digit = name + sizeof(start) - 1; *digit != '\0'; digit++) {
        if (*digit < '0' || *digit > '9' || number > 99) {
            return -1;
        }
        number = number * 10 + *digit - '0';
    }
    return number;
}

static void join(struct Terminal* terminal) {
    terminal_set_session(terminal, own_number(), tasks_program(tasks_current())->group);
    terminal_join(terminal);
    program()->terminal = terminal;
}

int64_t linux_open_terminal(const char* name, int flags, struct Stream** stream) {
    bool is_new = strcmp(name, "/dev/ptmx") == 0 || strcmp(name, "/dev/pts/ptmx") == 0;
    bool is_own = strcmp(name, "/dev/tty") == 0;
    int number = linux_terminal_number(name);
    struct Terminal* terminal;

    *stream = NULL;
    if (is_own && program()->session == 0) {
        return 0; // the window
    }
    if (!is_new && !is_own) {
        if (number == console_number(console_current())) {
            return 0;
        }
        if (number < 0) {
            return LINUX_NOT_FOUND;
        }
    }

    terminal = is_new ? terminal_make() : is_own ? program()->terminal : terminal_find(number);
    if (terminal == NULL) {
        return is_new ? LINUX_DISK_FULL : is_own ? LINUX_NO_ADDRESS : LINUX_NOT_FOUND;
    }
    enum TerminalEnd end = is_new ? TERMINAL_KEEPER : TERMINAL_NORMAL;
    if (!is_new && !terminal_open(terminal, end)) {
        return LINUX_DEVICE_ERROR;
    }
    *stream = stream_make_terminal(terminal, end);
    if (*stream == NULL) {
        terminal_close(terminal, end);
        return LINUX_NO_MEMORY;
    }
    if (!is_new && !(flags & FLAG_NOT_MINE) && program()->session == own_number() && program()->terminal == NULL && terminal_session(terminal) == 0) {
        join(terminal);
    }
    return 0;
}

void linux_terminal_leave(struct LinuxProgram* leaving, int number) {
    struct Terminal* terminal = leaving->terminal;

    if (terminal == NULL) {
        return;
    }
    if (terminal_session(terminal) == number) { // everyone loses it
        terminal_end_session(terminal);
        for (int i = 1; i < MAX_TASKS; i++) {
            struct LinuxProgram* other = tasks_get(i)->state != TASK_FREE && tasks_get(i)->program == NULL ? tasks_get(i)->linux_program : NULL;

            if (other != NULL && other != leaving && other->terminal == terminal) {
                other->terminal = NULL;
                terminal_leave(terminal);
            }
        }
    }
    leaving->terminal = NULL;
    terminal_leave(terminal);
}

int64_t linux_get_session(int64_t number) {
    const struct Task* task = number == 0 ? tasks_program(tasks_current()) : number > 0 && number < MAX_TASKS ? tasks_get(number) : NULL;

    if (task == NULL || task->state == TASK_FREE || task->program != NULL || task->is_system || !tasks_are_near(task, tasks_current())) {
        return LINUX_NO_PROGRAM;
    }
    return task->linux_program != NULL && task->linux_program->session != 0 ? task->linux_program->session : tasks_number(tasks_first(task));
}

// ---- Settings ----

#define GET_SETTINGS 0x5401
#define SET_SETTINGS 0x5402 // and the two after it, which also wait or forget keys
#define SEND_BREAK 0x5409
#define HOLD 0x540A
#define FORGET 0x540B
#define ONLY_ONE 0x540C
#define NOT_ONLY_ONE 0x540D
#define MAKE_MINE 0x540E
#define GET_GROUP 0x540F
#define SET_GROUP 0x5410
#define GET_PRINTED 0x5411
#define GET_SIZE 0x5413
#define SET_SIZE 0x5414
#define LEAVE 0x5422
#define SEND_LONG_BREAK 0x5425
#define GET_SESSION 0x5429
#define OPEN_OTHER_END 0x5441
#define GET_NUMBER 0x80045430
#define SET_LOCK 0x40045431
#define GET_LOCK 0x80045439

static int64_t give(uint64_t address, const void* data, uint64_t size) {
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) address, data, size);
    return 0;
}

static int64_t take(uint64_t address, void* data, uint64_t size) {
    if (!user_memory_check(address, size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(data, (const void*) address, size);
    return 0;
}

static int64_t give_number(uint64_t address, int32_t number) {
    return give(address, &number, sizeof(number));
}

static int64_t set_group(struct Terminal* terminal, uint64_t address) {
    int32_t group;
    int64_t problem = take(address, &group, sizeof(group));

    if (problem != 0) {
        return problem;
    }
    if (group < 0) {
        return LINUX_BAD_VALUE;
    }
    for (int i = 1; i < MAX_TASKS; i++) {
        const struct Task* task = tasks_get(i);

        if (task->state != TASK_FREE && task->program == NULL && task->group == group && task->linux_program != NULL
            && task->linux_program->session == terminal_session(terminal)) {
            terminal_set_group(terminal, group);
            return 0;
        }
    }
    return LINUX_NOT_PERMITTED;
}

static int64_t make_mine(struct Terminal* terminal) {
    if (program()->terminal == terminal) {
        return 0;
    }
    if (program()->session != own_number() || program()->terminal != NULL || terminal_session(terminal) != 0) {
        return LINUX_NOT_PERMITTED;
    }
    join(terminal);
    return 0;
}

static int64_t open_other_end(struct Terminal* terminal, int flags) {
    if (!terminal_open(terminal, TERMINAL_NORMAL)) {
        return LINUX_DEVICE_ERROR;
    }
    struct Stream* stream = stream_make_terminal(terminal, TERMINAL_NORMAL);
    if (stream == NULL) {
        terminal_close(terminal, TERMINAL_NORMAL);
        return LINUX_NO_MEMORY;
    }
    return linux_add_stream(LINUX_TERMINAL, stream, flags);
}

int64_t linux_made_terminal_settings(struct Stream* stream, uint64_t command, uint64_t address) {
    struct Terminal* terminal = stream->terminal;
    bool is_keeper = stream->terminal_end == TERMINAL_KEEPER;
    bool is_mine = is_keeper || program()->terminal == terminal;
    uint16_t size[4];
    int32_t number;
    int64_t problem;

    switch (command) {
        case GET_SETTINGS: return give(address, terminal_settings(terminal), sizeof(struct LinuxTerminal));
        case SET_SETTINGS:
        case SET_SETTINGS + 1:
        case SET_SETTINGS + 2: {
            struct LinuxTerminal settings;

            problem = take(address, &settings, sizeof(settings));
            if (problem != 0) {
                return problem;
            }
            if (command == SET_SETTINGS + 2) {
                terminal_forget(terminal, TERMINAL_NORMAL, true, false);
            }
            *terminal_settings(terminal) = settings;
            terminal_settings_changed(terminal);
            return 0;
        }
        case GET_SIZE: return give(address, terminal_size(terminal), sizeof(size));
        case SET_SIZE:
            problem = take(address, size, sizeof(size));
            if (problem == 0) {
                terminal_set_size(terminal, size);
            }
            return problem;
        case GET_GROUP: return is_mine ? give_number(address, terminal_group(terminal)) : LINUX_NOT_A_TERMINAL;
        case SET_GROUP: return is_mine ? set_group(terminal, address) : LINUX_NOT_A_TERMINAL;
        case GET_SESSION: return is_mine && terminal_session(terminal) != 0 ? give_number(address, terminal_session(terminal)) : LINUX_NOT_A_TERMINAL;
        case GET_PRINTED: return give_number(address, is_keeper ? 0 : terminal_waiting(terminal, TERMINAL_KEEPER));
        case FORGET:
            if (address > 2) {
                return LINUX_BAD_VALUE;
            }
            terminal_forget(terminal, stream->terminal_end, address != 1, address != 0);
            return 0;
        case SEND_BREAK:
        case SEND_LONG_BREAK:
        case HOLD:
        case ONLY_ONE:
        case NOT_ONLY_ONE: return 0; // these are about cables
        case MAKE_MINE: return is_keeper ? LINUX_NOT_A_TERMINAL : make_mine(terminal);
        case LEAVE:
            if (program()->terminal != terminal) {
                return LINUX_NOT_A_TERMINAL;
            }
            linux_terminal_leave(program(), own_number());
            return 0;
        default: break;
    }
    if (!is_keeper) {
        return command == GET_NUMBER || command == SET_LOCK || command == GET_LOCK || command == OPEN_OTHER_END ? LINUX_NOT_A_TERMINAL : LINUX_BAD_VALUE;
    }
    switch (command) {
        case GET_NUMBER: return give_number(address, terminal_number(terminal));
        case SET_LOCK:
            problem = take(address, &number, sizeof(number));
            if (problem == 0) {
                terminal_set_locked(terminal, number != 0);
            }
            return problem;
        case GET_LOCK: return give_number(address, 0);
        case OPEN_OTHER_END: return open_other_end(terminal, address & ~(uint64_t) FLAG_NOT_MINE);
        default: return LINUX_BAD_VALUE;
    }
}
