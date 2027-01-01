#include "linux_calls.h"
#include "clock.h"
#include "input.h"
#include "permissions.h"
#include "print.h"
#include "program.h"
#include "random.h"
#include "string.h"
#include "timer.h"
#include "user_memory.h"
#include "user_mode.h"
#include "version.h"

#define USER_ADMIN 0 // what Linux calls root
#define USER_NORMAL 1000

// Copy an answer to the program.
static int64_t give(uint64_t address, const void* data, uint64_t size) {
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) address, data, size);
    return 0;
}

// ---- Time ----

struct Time {
    int64_t seconds;
    int64_t rest; // in billionths, or millionths for some calls
};

#define CLOCK_REAL 0
#define CLOCK_COARSE_REAL 5

static uint64_t program_ms() {
    return timer_ms() - tasks_current()->linux_program->start_time;
}

// False if there is no such clock.
static bool read_clock(int clock, uint64_t* ms) {
    switch (clock) {
        case CLOCK_REAL:
        case CLOCK_COARSE_REAL:
            *ms = clock_ms();
            return true;
        case 1: // since the start, in several ways
        case 4:
        case 6:
        case 7:
            *ms = timer_ms();
            return true;
        case 2: // what the program used; we only know how long it runs
        case 3:
            *ms = program_ms();
            return true;
        default:
            return false;
    }
}

int64_t linux_get_time(int clock, uint64_t address) {
    uint64_t ms;

    if (!read_clock(clock, &ms)) {
        return LINUX_BAD_VALUE;
    }
    struct Time time = { ms / 1000, ms % 1000 * 1000000 };
    return give(address, &time, sizeof(time));
}

int64_t linux_get_time_of_day(uint64_t address) {
    struct Time time = { clock_ms() / 1000, clock_ms() % 1000 * 1000 };

    return address == 0 ? 0 : give(address, &time, sizeof(time));
}

int64_t linux_get_seconds(uint64_t address) {
    int64_t seconds = clock_ms() / 1000;
    int64_t result = address == 0 ? 0 : give(address, &seconds, sizeof(seconds));

    return result == 0 ? seconds : result;
}

int64_t linux_get_times(uint64_t address) {
    int64_t times[4] = { program_ms() / 10 }; // in hundredths
    int64_t result = address == 0 ? 0 : give(address, times, sizeof(times));

    return result == 0 ? (int64_t) (timer_ms() / 10) : result;
}

// The time can be how long to wait, or with a flag, when to stop.
int64_t linux_sleep(int clock, int flags, uint64_t address) {
    struct Time time;
    uint64_t now;

    if (!user_memory_check(address, sizeof(time), false)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&time, (const void*) address, sizeof(time));
    if (!read_clock(clock, &now) || time.seconds < 0 || time.rest < 0 || time.rest > 999999999) {
        return LINUX_BAD_VALUE;
    }

    uint64_t seconds = (uint64_t) time.seconds < UINT32_MAX ? (uint64_t) time.seconds : UINT32_MAX;
    uint64_t wait = seconds * 1000 + (time.rest + 999999) / 1000000;
    if (flags & 1) {
        wait = wait > now ? wait - now : 0;
    }

    uint64_t start = timer_ms();
    while (timer_ms() - start < wait && !tasks_current()->is_stop_wanted) {
        timer_rest();
    }
    return 0;
}

// ---- About the system ----

int64_t linux_get_names(uint64_t address) {
    // Programs check the first and third, so those have to be Linux.
    static const char* const names[6] = { "Linux", "folf-os", "5.15.0", "Folf-OS " SYSTEM_VERSION, "x86_64", "(none)" };
    char data[6][65] = { 0 };

    for (int i = 0; i < 6; i++) {
        memcpy(data[i], names[i], strlen(names[i]));
    }
    return give(address, data, sizeof(data));
}

#define LIMIT_STACK 3
#define LIMIT_CORE 4
#define LIMIT_FILES 7
#define NUM_LIMITS 16

int64_t linux_get_limit(int which, uint64_t address) {
    if (which < 0 || which >= NUM_LIMITS) {
        return LINUX_BAD_VALUE;
    }

    uint64_t limit = which == LIMIT_STACK ? USER_LINUX_STACK_SIZE : which == LIMIT_FILES ? LINUX_FILES : which == LIMIT_CORE ? 0 : UINT64_MAX;
    uint64_t limits[2] = { limit, limit }; // now, and at most
    return address == 0 ? 0 : give(address, limits, sizeof(limits));
}

int64_t linux_get_usage(uint64_t address) {
    int64_t usage[18] = { program_ms() / 1000, program_ms() % 1000 * 1000 };

    return give(address, usage, sizeof(usage));
}

int64_t linux_get_random(uint64_t address, uint64_t size) {
    if (size > LINUX_BYTES_PER_TURN) {
        size = LINUX_BYTES_PER_TURN;
    }
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    random_bytes((uint8_t*) address, size);
    return size;
}

int64_t linux_get_user() {
    return !permissions_is_portable() && permissions_is_admin() ? USER_ADMIN : USER_NORMAL;
}

int64_t linux_get_priority(uint64_t address) {
    int32_t priority = 0; // they are all the same

    return give(address, &priority, sizeof(priority));
}

// ---- The program itself ----

#define SET_THREAD 0x1002
#define GET_THREAD 0x1003
#define HIGHEST_ADDRESS 0x7FFFFFFFF000 // the CPU refuses some above this

int64_t linux_set_thread(uint64_t command, uint64_t address) {
    struct Task* task = tasks_current();

    if (command == GET_THREAD) {
        return give(address, &task->thread_pointer, sizeof(task->thread_pointer));
    }
    if (command != SET_THREAD) {
        return LINUX_BAD_VALUE;
    }
    if (address >= HIGHEST_ADDRESS) {
        return LINUX_NOT_PERMITTED;
    }
    task->thread_pointer = address;
    user_mode_set_thread_pointer(address);
    return 0;
}

#define NUM_SIGNALS 64
#define SIGNAL_KILL 9
#define SIGNAL_STOP 19
#define ACTION_SIZE 32
#define ACTION_IGNORE 1

static uint64_t signal_bit(uint64_t signal) {
    return 1ull << (signal - 1);
}

// Signals can't call a function of the program yet. Only remember which ones it wants
// to ignore.
int64_t linux_set_signal(uint64_t signal, uint64_t action, uint64_t old, uint64_t size) {
    struct LinuxProgram* program = tasks_current()->linux_program;

    if (signal < 1 || signal > NUM_SIGNALS || size != 8 || (action != 0 && (signal == SIGNAL_KILL || signal == SIGNAL_STOP))) {
        return LINUX_BAD_VALUE;
    }
    if (action != 0 && !user_memory_check(action, ACTION_SIZE, false)) {
        return LINUX_BAD_ADDRESS;
    }

    uint64_t new_action = action != 0 ? *(const uint64_t*) action : 0;
    if (old != 0) {
        uint64_t data[ACTION_SIZE / 8] = { program->ignored_signals & signal_bit(signal) ? ACTION_IGNORE : 0 };
        int64_t result = give(old, data, sizeof(data));

        if (result != 0) {
            return result;
        }
    }
    if (action != 0) {
        program->ignored_signals &= ~signal_bit(signal);
        if (new_action == ACTION_IGNORE) {
            program->ignored_signals |= signal_bit(signal);
        }
    }
    return 0;
}

// Child, continue, urgent and window changes do nothing unless a program asks.
#define HARMLESS_SIGNALS (1ull << 16 | 1ull << 17 | 1ull << 22 | 1ull << 27)

int64_t linux_send_signal(uint64_t task, uint64_t signal) {
    struct LinuxProgram* program = tasks_current()->linux_program;

    // a program can only send them to itself
    if (task != (uint64_t) tasks_number(tasks_current()) && task != 0) {
        return LINUX_NOT_PERMITTED;
    }
    if (signal > NUM_SIGNALS) {
        return LINUX_BAD_VALUE;
    }
    if (signal == 0 || ((program->ignored_signals | HARMLESS_SIGNALS) & signal_bit(signal))) {
        return 0;
    }

    // the same look as when the CPU finds a problem (see crash.c)
    input_make_room();
    print_start_line();
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(tasks_current()->name);
    print_str(" crashed: It gave up (signal ");
    print_number(signal);
    print_str(")\n");
    program_crashed();
}
