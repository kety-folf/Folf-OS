#include "linux_calls.h"
#include "clock.h"
#include "memory.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

// Open files that only tell a program when something happened: a counter that other
// programs or threads add to ("eventfd"), a timer ("timerfd") and signals ("signalfd"). So
// a program can wait for them together with its other files. What happens to files on the
// disk is in linux_changes.c.

#define FLAG_SINGLE 1 // take only 1 from a counter, instead of everything
#define FLAG_BOTH 2 // open for reading and writing
#define FLAG_DONT_WAIT 04000
#define FLAG_CLOSE_ON_START 02000000
#define NORMAL_FLAGS (FLAG_DONT_WAIT | FLAG_CLOSE_ON_START)

#define MOST_COUNT (UINT64_MAX - 1)

#define TIMER_IS_UNTIL 1
#define TIMER_STOP_ON_CHANGE 2 // of the clock, which never changes here
#define PER_SECOND 1000000000ull
#define PER_MS 1000000ull

#define NEVER_TAKEN (SIGNAL_BIT(SIGNAL_KILL) | SIGNAL_BIT(19))
#define FIRST_SIGNALS (SIGNAL_BIT(4) | SIGNAL_BIT(5) | SIGNAL_BIT(7) | SIGNAL_BIT(8) | SIGNAL_BIT(11) | SIGNAL_BIT(31))

#define READY_READ 0x041
#define READY_WRITE 0x104

struct LinuxEvent {
    uint64_t num_reads;
    uint64_t num_writes;

    uint64_t count;
    bool is_single;

    int clock;
    uint64_t next; // in billionths of a second since the start, or 0 if it is off
    uint64_t every; // the same, or 0 for only once
    uint64_t old_rings; // those that aren't news any more

    uint64_t signals;
};

// As programs give and get it
struct TimerSetting {
    int64_t every[2]; // seconds and billionths
    int64_t left[2];
};

struct SignalInfo {
    uint32_t signal;
    uint32_t rest[31]; // we don't know who sent it
};

static int64_t make_event(enum LinuxFileKind kind, const struct LinuxEvent* start, int flags) {
    struct LinuxEvent* event = memory_alloc(sizeof(*event));

    if (event == NULL) {
        return LINUX_NO_MEMORY;
    }
    *event = *start;
    int64_t number = linux_add_file(kind, event, flags | FLAG_BOTH);
    if (number < 0) {
        memory_free(event);
    }
    return number;
}

// ---- Counters ----

int64_t linux_make_counter(uint32_t count, int flags) {
    struct LinuxEvent event = { .count = count, .is_single = flags & FLAG_SINGLE };

    return flags & ~(NORMAL_FLAGS | FLAG_SINGLE) ? LINUX_BAD_VALUE : make_event(LINUX_COUNTER, &event, flags & NORMAL_FLAGS);
}

static uint64_t take_count(struct LinuxEvent* event) {
    uint64_t taken = event->is_single && event->count > 0 ? 1 : event->count;

    event->count -= taken;
    return taken;
}

static int64_t add_count(struct LinuxEvent* event, uint64_t added) {
    if (added > MOST_COUNT - event->count) {
        return LINUX_TRY_AGAIN;
    }
    event->count += added;
    event->num_writes++;
    return sizeof(added);
}

// ---- Timers ----

static uint64_t now() {
    return timer_ms() * PER_MS;
}

// How often the time was up since the last read
static uint64_t count_rings(const struct LinuxEvent* event) {
    if (event->next == 0 || now() < event->next) {
        return 0;
    }
    return event->every == 0 ? 1 : (now() - event->next) / event->every + 1;
}

static uint64_t take_rings(struct LinuxEvent* event) {
    uint64_t rings = count_rings(event);

    if (rings > 0) {
        event->next = event->every == 0 ? 0 : event->next + rings * event->every;
        event->old_rings = 0;
    }
    return rings;
}

int64_t linux_make_timer(int clock, int flags) {
    struct LinuxEvent event = { .clock = clock };

    if (flags & ~NORMAL_FLAGS) {
        return LINUX_BAD_VALUE;
    }
    if (clock == 8 || clock == 9) {
        return LINUX_NOT_PERMITTED; // those would wake the computer
    }
    return clock == 0 || clock == 1 || clock == 7 ? make_event(LINUX_TIMER, &event, flags) : LINUX_BAD_VALUE;
}

static int64_t find_timer(uint64_t number, struct LinuxEvent** event) {
    const struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    *event = file->event;
    return file->kind == LINUX_TIMER ? 0 : LINUX_BAD_VALUE;
}

static void split_time(uint64_t time, int64_t parts[2]) {
    parts[0] = time / PER_SECOND;
    parts[1] = time % PER_SECOND;
}

static struct TimerSetting get_setting(const struct LinuxEvent* event) {
    struct TimerSetting setting;
    uint64_t next = event->every == 0 ? event->next : event->next + count_rings(event) * event->every;

    split_time(event->every, setting.every);
    split_time(next > now() ? next - now() : 0, setting.left);
    return setting;
}

int64_t linux_read_timer(uint64_t number, uint64_t address) {
    struct LinuxEvent* event;
    int64_t problem = find_timer(number, &event);

    if (problem != 0) {
        return problem;
    }
    if (!user_memory_check(address, sizeof(struct TimerSetting), true)) {
        return LINUX_BAD_ADDRESS;
    }
    struct TimerSetting setting = get_setting(event);
    if (event->every != 0 && count_rings(event) > event->old_rings) {
        event->num_reads++; // as on Linux, the next ring is news again
        event->old_rings = count_rings(event);
    }
    memcpy((void*) address, &setting, sizeof(setting));
    return 0;
}

static bool join_time(const int64_t parts[2], uint64_t* time) {
    uint64_t seconds = parts[0] < INT32_MAX ? parts[0] : INT32_MAX;

    *time = seconds * PER_SECOND + parts[1];
    return parts[0] >= 0 && parts[1] >= 0 && parts[1] < (int64_t) PER_SECOND;
}

int64_t linux_change_timer(uint64_t number, int flags, uint64_t address, uint64_t old) {
    struct LinuxEvent* event;
    struct TimerSetting setting;
    uint64_t every, left;

    if (!user_memory_check(address, sizeof(setting), false)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&setting, (const void*) address, sizeof(setting));
    if ((flags & ~(TIMER_IS_UNTIL | TIMER_STOP_ON_CHANGE)) || !join_time(setting.every, &every) || !join_time(setting.left, &left)) {
        return LINUX_BAD_VALUE;
    }
    int64_t problem = find_timer(number, &event);
    if (problem != 0) {
        return problem;
    }
    if (old != 0 && !user_memory_check(old, sizeof(setting), true)) {
        return LINUX_BAD_ADDRESS;
    }

    setting = get_setting(event);
    event->num_reads++; // what happened before doesn't count any more
    event->every = every;
    event->next = 0;
    event->old_rings = 0;
    if (left != 0) {
        uint64_t start = !(flags & TIMER_IS_UNTIL) ? 0 : event->clock == 0 ? clock_ms() * PER_MS : now();

        event->next = now() + (left > start ? left - start : 0);
        event->next = event->next != 0 ? event->next : 1;
    }
    if (old != 0) {
        memcpy((void*) old, &setting, sizeof(setting));
    }
    return 0;
}

// ---- Signals ----

static uint64_t signals_taken = 0; // since the start, by all programs

uint64_t linux_waiting_signals() {
    return tasks_current()->signals_waiting | tasks_program(tasks_current())->signals_for_any;
}

int linux_take_signal(uint64_t wanted) {
    struct Task* task = tasks_current();
    volatile uint64_t* places[2] = { &task->signals_waiting, &tasks_program(task)->signals_for_any };

    for (int i = 0; i < 2; i++) {
        uint64_t signals = *places[i] & wanted;

        if (signals != 0) {
            int signal = __builtin_ctzll(signals & FIRST_SIGNALS ? signals & FIRST_SIGNALS : signals) + 1;

            signals_taken++;
            __atomic_and_fetch(places[i], ~SIGNAL_BIT(signal), __ATOMIC_SEQ_CST);
            return signal;
        }
    }
    return 0;
}

int64_t linux_make_signal_file(int number, uint64_t address, uint64_t size, int flags) {
    struct LinuxEvent event = { 0 };

    if (size != sizeof(event.signals)) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    if (flags & ~NORMAL_FLAGS) {
        return LINUX_BAD_VALUE;
    }
    memcpy(&event.signals, (const void*) address, size);
    event.signals &= ~NEVER_TAKEN;
    if (number == -1) {
        return make_event(LINUX_SIGNALS_FILE, &event, flags);
    }

    const struct LinuxFile* file = linux_get_file((uint32_t) number);
    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (file->kind != LINUX_SIGNALS_FILE) {
        return LINUX_BAD_VALUE;
    }
    file->event->signals = event.signals;
    signals_taken++; // maybe others are ready now
    return number;
}

static int64_t read_signals(struct LinuxEvent* event, uint64_t address, uint64_t size) {
    int64_t done = 0;

    if (size < sizeof(struct SignalInfo)) {
        return LINUX_BAD_VALUE;
    }
    while (size - done >= sizeof(struct SignalInfo)) {
        struct SignalInfo info = { .signal = linux_take_signal(event->signals) };

        if (info.signal == 0) {
            break;
        }
        memcpy((void*) (address + done), &info, sizeof(info));
        done += sizeof(info);
    }
    return done > 0 ? done : LINUX_TRY_AGAIN;
}

// ---- For all of them ----

bool linux_is_event(const struct LinuxFile* file) {
    return file->kind == LINUX_COUNTER || file->kind == LINUX_TIMER || file->kind == LINUX_SIGNALS_FILE || file->kind == LINUX_CHANGES;
}

static int64_t try_read(struct LinuxFile* file, uint64_t address, uint64_t size) {
    struct LinuxEvent* event = file->event;
    uint64_t count;

    if (file->kind == LINUX_CHANGES) {
        return linux_read_changes(file->changes, address, size);
    }
    if (file->kind == LINUX_SIGNALS_FILE) {
        return read_signals(event, address, size);
    }
    if (size < sizeof(count)) {
        return LINUX_BAD_VALUE;
    }
    count = file->kind == LINUX_COUNTER ? take_count(event) : take_rings(event);
    if (count == 0) {
        return LINUX_TRY_AGAIN;
    }
    event->num_reads++;
    memcpy((void*) address, &count, sizeof(count));
    return sizeof(count);
}

static int64_t try_write(struct LinuxFile* file, uint64_t address, uint64_t size) {
    uint64_t added;

    if (file->kind != LINUX_COUNTER || size != sizeof(added)) {
        return LINUX_BAD_VALUE;
    }
    memcpy(&added, (const void*) address, sizeof(added));
    return added == UINT64_MAX ? LINUX_BAD_VALUE : add_count(file->event, added);
}

int64_t linux_use_event(struct LinuxFile* file, uint64_t address, uint64_t size, bool is_writing) {
    while (true) {
        int64_t result = is_writing ? try_write(file, address, size) : try_read(file, address, size);

        if (result != LINUX_TRY_AGAIN || (file->flags & FLAG_DONT_WAIT)) {
            return result;
        }
        if (tasks_is_interrupted()) {
            return LINUX_INTERRUPTED;
        }
        timer_rest();
    }
}

int16_t linux_event_ready(const struct LinuxFile* file) {
    const struct LinuxEvent* event = file->event;

    switch (file->kind) {
        case LINUX_COUNTER: return (event->count > 0 ? READY_READ & 1 : 0) | (event->count < MOST_COUNT ? READY_WRITE & 4 : 0);
        case LINUX_TIMER: return count_rings(event) > 0 ? READY_READ & 1 : 0;
        case LINUX_SIGNALS_FILE: return linux_waiting_signals() & event->signals ? READY_READ & 1 : 0;
        default: return linux_has_changes(file->changes) ? READY_READ : 0;
    }
}

uint64_t linux_event_news(const struct LinuxFile* file, int16_t wanted) {
    const struct LinuxEvent* event = file->event;

    switch (file->kind) {
        // what makes room is only news for those who want to write
        case LINUX_COUNTER: return event->num_writes * !!(wanted & READY_READ) + event->num_reads * !!(wanted & READY_WRITE);
        case LINUX_TIMER: return event->num_reads + (count_rings(event) > event->old_rings);
        case LINUX_SIGNALS_FILE:
            // the same signal can wait in both places
            return tasks_current()->signals_waiting + tasks_program(tasks_current())->signals_for_any * 0xC2B2AE3D27D4EB4F + signals_taken * 0x9E3779B97F4A7C15;
        default: return linux_changes_news(file->changes);
    }
}

void linux_close_event(struct LinuxFile* file) {
    if (file->kind == LINUX_CHANGES) {
        linux_end_changes(file->changes);
    } else {
        memory_free(file->event);
    }
}
