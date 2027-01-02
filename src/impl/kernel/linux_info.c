#include "linux_calls.h"
#include "clock.h"
#include "net.h"
#include "pages.h"
#include "permissions.h"
#include "random.h"
#include "string.h"
#include "swap.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "user_mode.h"
#include "version.h"

#define FIRST_SERVICE 60000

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

int64_t linux_get_clock_step(int clock, uint64_t address) {
    struct Time step = { 0, 1000000 };
    uint64_t ms;

    if (!read_clock(clock, &ms)) {
        return LINUX_BAD_VALUE;
    }
    return address == 0 ? 0 : give(address, &step, sizeof(step));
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
int64_t linux_read_timeout(int clock, bool is_until, uint64_t address, uint64_t* wait) {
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
    *wait = seconds * 1000 + (time.rest + 999999) / 1000000;
    if (is_until) {
        *wait = *wait > now ? *wait - now : 0;
    }
    return 0;
}

int64_t linux_sleep(int clock, int flags, uint64_t address, uint64_t rest) {
    uint64_t wait;
    int64_t problem = linux_read_timeout(clock, flags & 1, address, &wait);

    if (problem != 0) {
        return problem;
    }

    uint64_t start = timer_ms();
    while (timer_ms() - start < wait) {
        if (tasks_is_interrupted()) {
            uint64_t left = start + wait - timer_ms();
            struct Time time_left = { left / 1000, left % 1000 * 1000000 };

            return rest != 0 && !(flags & 1) && give(rest, &time_left, sizeof(time_left)) != 0 ? LINUX_BAD_ADDRESS : LINUX_INTERRUPTED;
        }
        timer_rest();
    }
    return 0;
}

// ---- About the system ----

int64_t linux_get_names(uint64_t address) {
    // Programs check the first and third, so those have to be Linux.
    const char* const names[6] = { "Linux", net_setup.computer_name, LINUX_VERSION, "Folf-OS " SYSTEM_VERSION, "x86_64", "(none)" };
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

int64_t linux_get_system(uint64_t address) {
    struct {
        uint64_t seconds;
        uint64_t loads[3]; // in parts of 65536
        uint64_t memory, memory_free, unused1[2], swap, swap_free;
        uint16_t programs;
        uint64_t unused2[2];
        uint32_t unit;
    } info = { .seconds = timer_ms() / 1000, .memory = pages_total(), .memory_free = pages_available(), .swap = swap_total(), .swap_free = swap_total() - swap_used(), .unit = PAGE_SIZE };

    for (int i = 0; i < 3; i++) {
        info.loads[i] = tasks_load(i) * 65536ull / 100;
    }
    info.programs = MAX_TASKS - 1 - tasks_count_free();
    return give(address, &info, sizeof(info));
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
    const struct Identity* identity = tasks_current()->identity;

    if (identity != NULL && identity->name[0] == '\0') {
        return FIRST_SERVICE + identity->service; // so they can't use each other's shared memory
    }
    return !permissions_is_portable() && permissions_is_admin() ? USER_ROOT : permissions_user_number();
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
