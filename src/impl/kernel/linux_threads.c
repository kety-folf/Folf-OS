#include "linux_calls.h"
#include "memory.h"
#include "processors.h"
#include "program.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

// Threads of Linux programs. They wait for each other with numbers in their memory, which
// Linux calls "futex": a thread sleeps while a number has some value, and another one
// changes it and then wakes the first. Everything else, such as locks, is done by the C
// library in the program.

// What a new thread shares and gets
#define SHARE_MEMORY 0x100
#define SHARE_FOLDER 0x200
#define SHARE_FILES 0x400
#define SHARE_SIGNALS 0x800
#define SAME_PROGRAM 0x10000
#define SHARE_ALL (SHARE_MEMORY | SHARE_FOLDER | SHARE_FILES | SHARE_SIGNALS | SAME_PROGRAM)
#define SET_POINTER 0x80000
#define SET_PARENT_NUMBER 0x100000
#define CLEAR_OWN_NUMBER 0x200000 // when it ends
#define SET_OWN_NUMBER 0x1000000
#define HIGHEST_ADDRESS 0x7FFFFFFFF000

// What to do with a number (FUTEX_ on Linux). The rest of the command are settings.
#define NUMBER_COMMAND 0x7F
#define NUMBER_REAL_CLOCK 0x100
#define NUMBER_PRIVATE 0x80 // no other program uses it
#define NUMBER_WAIT 0
#define NUMBER_WAKE 1
#define NUMBER_MOVE 3 // wake some, and let the others wait for another number
#define NUMBER_MOVE_IF 4 // but only if the number has this value
#define NUMBER_WAKE_CHANGE 5 // change another number, and maybe wake those who wait for it
#define NUMBER_WAIT_BITS 9 // also until a time of the clock
#define NUMBER_WAKE_BITS 10
#define ALL_BITS UINT32_MAX

// ---- Numbers ----

// Which number it is. In shared memory, each program can have another address for the same
// one, so that is the real address.
struct Number {
    const struct Task* program; // or NULL
    uint64_t address;
};

static struct Number get_number(uint64_t address, bool is_private) {
    uint64_t shared = is_private ? 0 : user_memory_find_shared(address);

    return shared != 0 ? (struct Number) { NULL, shared } : (struct Number) { tasks_program(tasks_current()), address };
}

// The one that waits for this number for the longest time, or NULL
static struct Task* find_waiting(struct Number number, uint32_t bits) {
    struct Task* found = NULL;

    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = tasks_get(i);

        if (task->state == TASK_FREE || task->linux_thread == NULL) {
            continue;
        }
        const struct LinuxThread* thread = task->linux_thread;
        if (thread->waits_for == number.address && thread->waits_in == number.program && (thread->wait_bits & bits)
            && (found == NULL || thread->wait_turn < found->linux_thread->wait_turn)) {
            found = task;
        }
    }
    return found;
}

static int64_t wake(struct Number number, int64_t count, uint32_t bits) {
    int64_t done = 0;

    while (done < count) {
        struct Task* task = find_waiting(number, bits);

        if (task == NULL) {
            break;
        }
        task->linux_thread->waits_for = 0;
        tasks_wake(task);
        done++;
    }
    return done;
}

static int64_t move(struct Number from, struct Number to, int64_t count) {
    int64_t done = 0;

    while (done < count && (from.address != to.address || from.program != to.program)) {
        struct Task* task = find_waiting(from, ALL_BITS);

        if (task == NULL) {
            break;
        }
        task->linux_thread->waits_for = to.address;
        task->linux_thread->waits_in = to.program;
        done++;
    }
    return done;
}

// The change, and when to wake, are all in one number. Returns what it was before.
static uint32_t change(uint64_t address, uint32_t how) {
    uint32_t* number = (uint32_t*) address;
    uint32_t value = (int32_t) (how << 8) >> 20;

    if (how >> 31) {
        value = 1u << (value & 31);
    }
    switch (how >> 28 & 7) {
        case 0: return __atomic_exchange_n(number, value, __ATOMIC_SEQ_CST);
        case 1: return __atomic_fetch_add(number, value, __ATOMIC_SEQ_CST);
        case 2: return __atomic_fetch_or(number, value, __ATOMIC_SEQ_CST);
        case 3: return __atomic_fetch_and(number, ~value, __ATOMIC_SEQ_CST);
        default: return __atomic_fetch_xor(number, value, __ATOMIC_SEQ_CST);
    }
}

static bool should_wake(int32_t before, uint32_t how) {
    int32_t value = (int32_t) (how << 20) >> 20;

    switch (how >> 24 & 15) {
        case 0: return before == value;
        case 1: return before != value;
        case 2: return before < value;
        case 3: return before <= value;
        case 4: return before > value;
        default: return before >= value;
    }
}

// Nothing else can run between looking at the number and waiting, so no wake is missed.
static int64_t wait(uint64_t address, struct Number number, uint32_t value, uint64_t ms, uint32_t bits) {
    static uint64_t next_turn = 0;
    struct LinuxThread* thread = tasks_current()->linux_thread;
    uint64_t start = timer_ms();

    if (*(const volatile uint32_t*) address != value) {
        return LINUX_TRY_AGAIN;
    }

    thread->waits_for = number.address;
    thread->waits_in = number.program;
    thread->wait_bits = bits;
    thread->wait_turn = next_turn++;
    while (thread->waits_for != 0) {
        bool is_late = timer_ms() - start >= ms;

        if (is_late || tasks_is_interrupted()) {
            thread->waits_for = 0;
            return is_late ? LINUX_TIME_IS_UP : LINUX_INTERRUPTED;
        }
        timer_rest();
    }
    return 0;
}

int64_t linux_use_number(uint64_t address, int command, uint32_t value, uint64_t time, uint64_t other_address, uint32_t last) {
    int kind = command & NUMBER_COMMAND;
    bool is_moving = kind == NUMBER_MOVE || kind == NUMBER_MOVE_IF;
    uint32_t bits = kind == NUMBER_WAIT_BITS || kind == NUMBER_WAKE_BITS ? last : ALL_BITS;
    uint64_t ms = UINT64_MAX;
    bool is_changing = kind == NUMBER_WAKE_CHANGE;

    if (address % sizeof(uint32_t) != 0 || ((is_moving || is_changing) && other_address % sizeof(uint32_t) != 0) || bits == 0) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, sizeof(uint32_t), false) || ((is_moving || is_changing) && !user_memory_check(other_address, sizeof(uint32_t), is_changing))) {
        return LINUX_BAD_ADDRESS;
    }
    if (is_changing && ((last >> 28 & 7) > 4 || (last >> 24 & 15) > 5)) {
        return LINUX_UNKNOWN_CALL;
    }

    struct Number number = get_number(address, command & NUMBER_PRIVATE);
    switch (kind) {
        case NUMBER_WAIT:
        case NUMBER_WAIT_BITS:
            if (time != 0) {
                int64_t problem = linux_read_timeout(command & NUMBER_REAL_CLOCK ? 0 : 1, kind == NUMBER_WAIT_BITS, time, &ms);
                if (problem != 0) {
                    return problem;
                }
            }
            return wait(address, number, value, ms, bits);
        case NUMBER_WAKE:
        case NUMBER_WAKE_BITS:
            return wake(number, (int32_t) value > 0 ? (int32_t) value : 1, bits); // as Linux does
        case NUMBER_WAKE_CHANGE: {
            uint32_t before = change(other_address, last);
            int64_t woken = wake(number, (int32_t) value > 0 ? (int32_t) value : 1, ALL_BITS);

            if (should_wake(before, last)) {
                woken += wake(get_number(other_address, command & NUMBER_PRIVATE), (int32_t) time > 0 ? (int32_t) time : 1, ALL_BITS);
            }
            return woken;
        }
        case NUMBER_MOVE:
        case NUMBER_MOVE_IF: {
            if ((int32_t) value < 0 || (int32_t) time < 0) {
                return LINUX_BAD_VALUE;
            }
            if (kind == NUMBER_MOVE_IF && *(const volatile uint32_t*) address != last) {
                return LINUX_TRY_AGAIN;
            }
            int64_t woken = wake(number, value, ALL_BITS);
            int64_t moved = move(number, get_number(other_address, command & NUMBER_PRIVATE), (int32_t) time);
            return kind == NUMBER_MOVE_IF ? woken + moved : woken;
        }
        default:
            return LINUX_UNKNOWN_CALL;
    }
}

// ---- Starting and ending ----

static void give_number(uint64_t address, int32_t number) {
    if (user_memory_check(address, sizeof(number), true)) {
        memcpy((void*) address, &number, sizeof(number));
    }
}

int64_t linux_start_thread(uint64_t flags, uint64_t stack, uint64_t parent_number, uint64_t own_number, uint64_t pointer) {
    struct Task* task = tasks_current();

    if ((flags & SHARE_ALL) != SHARE_ALL || stack == 0) {
        return LINUX_BAD_VALUE; // all or nothing
    }
    if ((flags & SET_POINTER) && pointer >= HIGHEST_ADDRESS) {
        return LINUX_NOT_PERMITTED;
    }

    struct Task* thread = program_new_thread();
    if (thread == NULL) {
        return LINUX_TRY_AGAIN;
    }
    thread->linux_thread = memory_alloc(sizeof(*thread->linux_thread));
    if (thread->linux_thread == NULL) {
        tasks_free(thread);
        return LINUX_NO_MEMORY;
    }

    int32_t number = tasks_number(thread);
    thread->linux_thread->start_state = *task->linux_thread->state;
    thread->linux_thread->start_state.rax = 0; // that is how it knows that it is the new one
    thread->linux_thread->start_state.rsp = stack;
    thread->linux_thread->number_address = flags & CLEAR_OWN_NUMBER ? own_number : 0;
    thread->thread_pointer = flags & SET_POINTER ? pointer : task->thread_pointer;
    thread->signals_blocked = task->signals_blocked;
    if (flags & SET_PARENT_NUMBER) {
        give_number(parent_number, number);
    }
    if (flags & SET_OWN_NUMBER) {
        give_number(own_number, number);
    }

    program_start_thread(thread, linux_run_copy);
    __asm__ volatile ("fxsave %0" : "=m"(thread->float_registers));
    return number;
}

void linux_exit_thread(int code) {
    struct LinuxThread* thread = tasks_current()->linux_thread;

    // Whoever waits for its end frees its stack after this. It is in the kernel, so it
    // doesn't need that any more.
    if (thread->number_address != 0) {
        give_number(thread->number_address, 0);
        wake(get_number(thread->number_address, false), 1, ALL_BITS);
    }
    program_exit_thread(code);
}

int64_t linux_set_number_address(uint64_t address) {
    tasks_current()->linux_thread->number_address = address;
    return tasks_number(tasks_current());
}

// Programs count these to decide how many threads they start.
int64_t linux_get_processors(int64_t number, uint64_t size, uint64_t address) {
    uint64_t processors = (1ull << processors_count()) - 1;

    if (number < 0 || number >= MAX_TASKS || (number > 0 && (tasks_get(number)->state == TASK_FREE || tasks_get(number)->is_system))) {
        return LINUX_NO_PROGRAM;
    }
    if (size < sizeof(processors) || size % sizeof(processors) != 0) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, sizeof(processors), true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) address, &processors, sizeof(processors));
    return sizeof(processors);
}
