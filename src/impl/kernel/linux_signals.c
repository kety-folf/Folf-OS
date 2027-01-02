#include "linux_calls.h"
#include "input.h"
#include "pages.h"
#include "print.h"
#include "program.h"
#include "string.h"
#include "timer.h"
#include "user_memory.h"

// Signals interrupt a program to tell it something. It can choose a function for
// each, which then runs as if the program had called it in between. What the program
// was doing is kept on its stack, and "rt_sigreturn" goes on with it.

#define NUM_SIGNALS LINUX_SIGNALS
#define ACTION_NORMAL 0
#define ACTION_IGNORE 1
#define FLAG_RESTART 0x10000000 // go on waiting after the signal
#define FLAG_OTHER_STACK 0x08000000
#define FLAG_NOT_BLOCKED 0x40000000 // it can come again while its function runs
#define FLAG_ONCE 0x80000000
#define NEVER_BLOCKED (SIGNAL_BIT(SIGNAL_KILL) | SIGNAL_BIT(SIGNAL_PAUSE))

// Those that mean the program itself found a problem
#define PROBLEM_SIGNALS (SIGNAL_BIT(3) | SIGNAL_BIT(4) | SIGNAL_BIT(5) | SIGNAL_BIT(6) | SIGNAL_BIT(7) | SIGNAL_BIT(8) | SIGNAL_BIT(11))

// Programs can see from these, which are after the normal registers, that AVX ones follow
#define MARK_START 464
#define MARK_BEFORE 0x46505853
#define MARK_AFTER 0x46505845 // right after all of them
#define NORMAL_SIZE 512
#define FLAG_HAS_MORE 1 // in the frame

#define BELOW_STACK 128 // programs may use this much below their stack
#define HIGHEST_ADDRESS 0x7FFFFFFFF000
#define SAFE_FLAGS 0xCD5 // those of calculations, and the direction
#define INTERRUPTS_ON 0x202

#define STACK_IS_USED 1
#define STACK_IS_OFF 2
#define STACK_OFF_MEANWHILE 0x80000000 // not while a function runs
#define SMALLEST_STACK 2048

struct OtherStack {
    uint64_t start;
    uint32_t flags;
    uint32_t unused;
    uint64_t size;
};

struct FloatsMark {
    uint32_t mark;
    uint32_t whole_size; // with the mark at the end
    uint64_t parts;
    uint32_t size;
};

// What the function finds on the stack. Programs know this layout.
struct SignalFrame {
    uint64_t return_address;

    uint64_t flags;
    uint64_t link;
    struct OtherStack stack;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, rflags;
    uint16_t cs, gs, fs, ss;
    uint64_t error_code, exception, old_blocked, bad_address;
    uint64_t floats; // where they are
    uint64_t unused[8];
    uint64_t blocked;

    int32_t signal;
    int32_t info[31];
};

static struct LinuxProgram* program() {
    return tasks_current()->linux_program;
}

static struct LinuxThread* thread() {
    return tasks_current()->linux_thread;
}

static struct Task* whole_program() {
    return tasks_program(tasks_current());
}

// ---- Settings ----

int64_t linux_set_signal(uint64_t signal, uint64_t address, uint64_t old, uint64_t size) {
    struct Task* task = whole_program();
    struct LinuxAction action;

    if (signal < 1 || signal > NUM_SIGNALS || size != 8 || (address != 0 && (SIGNAL_BIT(signal) & NEVER_BLOCKED))) {
        return LINUX_BAD_VALUE;
    }
    if ((address != 0 && !user_memory_check(address, sizeof(action), false)) || (old != 0 && !user_memory_check(old, sizeof(action), true))) {
        return LINUX_BAD_ADDRESS;
    }

    // both may be the same place
    if (address != 0) {
        memcpy(&action, (const void*) address, sizeof(action));
    }
    if (old != 0) {
        memcpy((void*) old, &program()->actions[signal - 1], sizeof(action));
    }
    if (address != 0) {
        uint64_t bit = SIGNAL_BIT(signal);

        program()->actions[signal - 1] = action;
        __atomic_and_fetch(&task->signals_caught, ~bit, __ATOMIC_SEQ_CST);
        __atomic_and_fetch(&task->signals_ignored, ~bit, __ATOMIC_SEQ_CST);
        if (action.function == ACTION_IGNORE) {
            __atomic_or_fetch(&task->signals_ignored, bit, __ATOMIC_SEQ_CST);
            __atomic_and_fetch(&task->signals_for_any, ~bit, __ATOMIC_SEQ_CST);
            for (int i = 1; i < MAX_TASKS; i++) {
                if (tasks_get(i)->state != TASK_FREE && tasks_program(tasks_get(i)) == task) {
                    __atomic_and_fetch(&tasks_get(i)->signals_waiting, ~bit, __ATOMIC_SEQ_CST);
                }
            }
        } else if (action.function != ACTION_NORMAL) {
            __atomic_or_fetch(&task->signals_caught, bit, __ATOMIC_SEQ_CST);
        }
    }
    return 0;
}

int64_t linux_block_signals(int how, uint64_t address, uint64_t old, uint64_t size) {
    struct Task* task = tasks_current();
    uint64_t before = task->signals_blocked;
    uint64_t signals;

    if (size != sizeof(signals) || (address != 0 && (how < 0 || how > 2))) {
        return LINUX_BAD_VALUE;
    }
    if ((address != 0 && !user_memory_check(address, size, false)) || (old != 0 && !user_memory_check(old, size, true))) {
        return LINUX_BAD_ADDRESS;
    }
    if (address != 0) {
        memcpy(&signals, (const void*) address, size);
        task->signals_blocked = (how == 0 ? before | signals : how == 1 ? before & ~signals : signals) & ~NEVER_BLOCKED;
    }
    if (old != 0) {
        memcpy((void*) old, &before, size);
    }
    return 0;
}

int64_t linux_wait_signal(uint64_t address, uint64_t size) {
    struct Task* task = tasks_current();
    uint64_t signals = task->signals_blocked;

    if (address != 0) {
        if (size != sizeof(signals)) {
            return LINUX_BAD_VALUE;
        }
        if (!user_memory_check(address, size, false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(&signals, (const void*) address, size);
    }

    // the old ones come back after the function
    thread()->has_old_blocked = true;
    thread()->old_blocked = task->signals_blocked;
    task->signals_blocked = signals & ~NEVER_BLOCKED;
    while (!tasks_is_interrupted()) {
        timer_rest();
    }
    return LINUX_INTERRUPTED;
}

int64_t linux_get_waiting_signals(uint64_t address, uint64_t size) {
    uint64_t signals = linux_waiting_signals() & tasks_current()->signals_blocked;

    if (size > sizeof(signals)) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) address, &signals, size);
    return 0;
}

int64_t linux_wait_for_signals(uint64_t address, uint64_t info, uint64_t time, uint64_t size) {
    int32_t details[32] = { 0 }; // we don't know who sent it
    uint64_t signals;
    int64_t wait;

    if (size != sizeof(signals)) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, size, false) || (info != 0 && !user_memory_check(info, sizeof(details), true))) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&signals, (const void*) address, size);
    int64_t problem = linux_read_wait(time, &wait);
    if (problem != 0) {
        return problem;
    }

    uint64_t start = timer_ms();
    while ((details[0] = linux_take_signal(signals & ~NEVER_BLOCKED)) == 0) {
        if (wait >= 0 && timer_ms() - start >= (uint64_t) wait) {
            return LINUX_TRY_AGAIN;
        }
        if (tasks_is_interrupted()) {
            return LINUX_INTERRUPTED;
        }
        timer_rest();
    }
    if (info != 0) {
        memcpy((void*) info, details, sizeof(details));
    }
    return details[0];
}

int64_t linux_block_for_call(uint64_t address, uint64_t size) {
    struct Task* task = tasks_current();
    uint64_t signals;

    if (address == 0) {
        return 0;
    }
    if (size != sizeof(signals)) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&signals, (const void*) address, size);
    thread()->has_old_blocked = true;
    thread()->old_blocked = task->signals_blocked;
    task->signals_blocked = signals & ~NEVER_BLOCKED;
    return 0;
}

int64_t linux_unblock_after_call(int64_t result) {
    // if a signal ended it, the old ones come back after its function
    if (thread()->has_old_blocked && result != LINUX_INTERRUPTED) {
        thread()->has_old_blocked = false;
        tasks_current()->signals_blocked = thread()->old_blocked;
    }
    return result;
}

// ---- Alarms ----

struct Timer { // in seconds and millionths
    int64_t every[2];
    int64_t left[2];
};

static uint64_t get_alarm_left() {
    const struct Task* task = whole_program();

    // never 0 if there is one
    return task->alarm_at == 0 ? 0 : task->alarm_at > timer_ms() ? task->alarm_at - timer_ms() : 1;
}

int64_t linux_set_alarm(uint32_t seconds) {
    uint64_t left = get_alarm_left();

    whole_program()->alarm_at = seconds != 0 ? timer_ms() + seconds * 1000ull : 0;
    whole_program()->alarm_every = 0;
    return (left + 999) / 1000;
}

int64_t linux_get_timer(int which, uint64_t address) {
    uint64_t left = get_alarm_left();
    uint64_t every = whole_program()->alarm_every;
    struct Timer timer = { { every / 1000, every % 1000 * 1000 }, { left / 1000, left % 1000 * 1000 } };

    if (which != 0) {
        return LINUX_BAD_VALUE; // those that count how long the program calculates
    }
    if (!user_memory_check(address, sizeof(timer), true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) address, &timer, sizeof(timer));
    return 0;
}

static bool read_timer_value(const int64_t value[2], uint64_t* ms) {
    *ms = (value[0] < UINT32_MAX ? (uint64_t) value[0] : UINT32_MAX) * 1000 + (value[1] + 999) / 1000;
    return value[0] >= 0 && value[1] >= 0 && value[1] <= 999999;
}

int64_t linux_set_timer(int which, uint64_t address, uint64_t old) {
    struct Timer timer = { 0 };
    uint64_t every, left;

    if (which != 0) {
        return LINUX_BAD_VALUE;
    }
    if (address != 0) {
        if (!user_memory_check(address, sizeof(timer), false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(&timer, (const void*) address, sizeof(timer));
    }
    if (!read_timer_value(timer.every, &every) || !read_timer_value(timer.left, &left)) {
        return LINUX_BAD_VALUE;
    }
    int64_t result = old != 0 ? linux_get_timer(which, old) : 0;
    if (result == 0) {
        whole_program()->alarm_at = left != 0 ? timer_ms() + left : 0;
        whole_program()->alarm_every = every;
    }
    return result;
}

// ---- Sending ----

// The program gave up.
__attribute__((noreturn))
static void give_up(int signal) {
    if (whole_program()->is_ending) {
        program_stop(); // another thread was first
    }
    whole_program()->signal = signal;
    if (!(SIGNAL_BIT(signal) & PROBLEM_SIGNALS)) {
        program_stop();
    }

    if (program()->session != 0) {
        program_crashed(); // it doesn't belong to this window, so another program tells the user
    }

    // the same look as when the CPU finds a problem (see crash.c)
    if (!tasks_is_foreground()) {
        input_make_room();
    }
    print_start_line();
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(tasks_current()->name);
    print_str(" crashed: It gave up (signal ");
    print_number(signal);
    print_str(")\n");
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    program_crashed();
}

static bool is_target(const struct Task* other, int64_t number) {
    const struct Task* task = whole_program();

    if (other->state == TASK_FREE || other->program != NULL || other->is_system || !tasks_are_near(other, task)) {
        return false;
    }
    return number > 0 ? tasks_number(other) == number : other->group == (number == 0 ? task->group : -number);
}

// It sent one to itself. This may not return.
static void check_own_signal(int signal) {
    if (tasks_current()->is_stop_wanted && whole_program()->signal == signal) {
        give_up(signal);
    }
    if (signal == SIGNAL_WAIT_FOR_KEYS) {
        timer_rest(); // a program that isn't in the foreground tries this again and again
    }
}

int64_t linux_send_signal(int64_t number, uint64_t signal) {
    struct Task* task = whole_program();
    bool is_found = false;

    if (signal > NUM_SIGNALS) {
        return LINUX_BAD_VALUE;
    }
    if (number == -1) {
        return LINUX_NOT_PERMITTED; // that would be everything
    }
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* other = tasks_get(i);

        if (!is_target(other, number)) {
            continue;
        }
        is_found = true;
        if (signal != 0 && other != task && other->state != TASK_ENDED) {
            tasks_interrupt(other, signal);
        }
    }
    if (!is_found) {
        return LINUX_NO_PROGRAM;
    }

    // itself comes last, because this may not return
    if (signal != 0 && is_target(task, number)) {
        tasks_interrupt(task, signal);
        check_own_signal(signal);
    }
    return 0;
}

int64_t linux_send_thread_signal(int64_t program_number, int64_t number, uint64_t signal) {
    struct Task* other = number > 0 && number < MAX_TASKS ? tasks_get(number) : NULL;

    if (signal > NUM_SIGNALS || number <= 0) {
        return LINUX_BAD_VALUE;
    }
    if (other == NULL || other->state == TASK_FREE || other->is_system || !tasks_are_near(other, tasks_current())
        || (program_number > 0 && tasks_number(tasks_program(other)) != program_number)) {
        return LINUX_NO_PROGRAM;
    }
    if (signal != 0 && other->state != TASK_ENDED) {
        tasks_interrupt_thread(other, signal);
        if (other == tasks_current()) {
            check_own_signal(signal);
        }
    }
    return 0;
}

// ---- Running the function ----

static bool is_on_other_stack(uint64_t position) {
    return position > thread()->signal_stack && position - thread()->signal_stack <= thread()->signal_stack_size
        && !(thread()->signal_stack_flags & STACK_OFF_MEANWHILE);
}

static struct OtherStack get_stack(uint64_t position) {
    struct OtherStack stack = { .start = thread()->signal_stack, .size = thread()->signal_stack_size };

    stack.flags = stack.size == 0 ? STACK_IS_OFF : (is_on_other_stack(position) ? STACK_IS_USED : 0) | thread()->signal_stack_flags;
    return stack;
}

int64_t linux_set_signal_stack(const struct CpuState* state, uint64_t address, uint64_t old) {
    struct OtherStack before = get_stack(state->rsp);
    struct OtherStack stack;

    if (address != 0) {
        if (!user_memory_check(address, sizeof(stack), false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(&stack, (const void*) address, sizeof(stack));
        uint32_t mode = stack.flags & ~STACK_OFF_MEANWHILE;

        if (is_on_other_stack(state->rsp)) {
            return LINUX_NOT_PERMITTED;
        }
        if (mode != 0 && mode != STACK_IS_USED && mode != STACK_IS_OFF) {
            return LINUX_BAD_VALUE;
        }
        if (mode == STACK_IS_OFF) {
            stack.start = 0;
            stack.size = 0;
        } else if (stack.size < SMALLEST_STACK) {
            return LINUX_NO_MEMORY;
        }
    }
    if (old != 0 && !user_memory_check(old, sizeof(before), true)) {
        return LINUX_BAD_ADDRESS;
    }
    if (address != 0) {
        thread()->signal_stack = stack.start;
        thread()->signal_stack_size = stack.size;
        thread()->signal_stack_flags = stack.flags & STACK_OFF_MEANWHILE;
    }
    if (old != 0) {
        memcpy((void*) old, &before, sizeof(before));
    }
    return 0;
}

// What the CPU found wrong, for the function of a signal. All 0 for other signals.
struct Problem {
    int reason;
    uint64_t address;
    uint64_t error_code;
    uint64_t exception;
};

static uint32_t floats_used() {
    return floats_have_avx() ? FLOATS_SIZE + sizeof(uint32_t) : NORMAL_SIZE;
}

static void give_floats(uint64_t address) {
    uint8_t floats[FLOATS_SIZE] __attribute__((aligned(FLOATS_ALIGNMENT)));
    struct FloatsMark mark = { MARK_BEFORE, floats_used(), 7, FLOATS_SIZE };
    uint32_t end = MARK_AFTER;

    floats_clear(floats);
    floats_save(floats);
    if (floats_have_avx()) {
        memcpy(floats + MARK_START, &mark, sizeof(mark));
        memcpy((void*) (address + FLOATS_SIZE), &end, sizeof(end));
    }
    memcpy((void*) address, floats, floats_have_avx() ? FLOATS_SIZE : NORMAL_SIZE);
}

// The program could have changed them, or made its own.
static bool take_floats(uint64_t address) {
    uint8_t floats[FLOATS_SIZE] __attribute__((aligned(FLOATS_ALIGNMENT)));
    bool has_avx = false;

    if (!user_memory_check(address, NORMAL_SIZE, false)) {
        return false;
    }
    floats_clear(floats);
    memcpy(floats, (const void*) address, NORMAL_SIZE);
    if (floats_have_avx() && *(uint32_t*) (floats + MARK_START) == MARK_BEFORE) {
        if (!user_memory_check(address, FLOATS_SIZE, false)) {
            return false;
        }
        memcpy(floats, (const void*) address, FLOATS_SIZE);
        has_avx = true;
    }
    floats_load_unsafe(floats, has_avx);
    return true;
}

static bool make_frame(struct CpuState* state, int signal, uint64_t blocked, struct Problem problem) {
    const struct LinuxAction* action = &program()->actions[signal - 1];
    bool is_other = (action->flags & FLAG_OTHER_STACK) && thread()->signal_stack_size != 0 && !is_on_other_stack(state->rsp);
    uint64_t top = is_other ? thread()->signal_stack + thread()->signal_stack_size : state->rsp - BELOW_STACK;
    uint64_t floats_address = (top - floats_used()) / FLOATS_ALIGNMENT * FLOATS_ALIGNMENT;
    uint64_t address = (floats_address - sizeof(struct SignalFrame)) / 16 * 16 - 8;

    if (top < USER_LOW_START || (is_other && address < thread()->signal_stack) || !user_memory_check(address, top - address, true)
        || action->function >= HIGHEST_ADDRESS) {
        return false;
    }

    struct SignalFrame* frame = (struct SignalFrame*) address;
    memset(frame, 0, sizeof(*frame));
    *frame = (struct SignalFrame) {
        .return_address = action->return_address,
        .flags = floats_have_avx() ? FLAG_HAS_MORE : 0,
        .stack = get_stack(state->rsp),
        .r8 = state->r8, .r9 = state->r9, .r10 = state->r10, .r11 = state->r11,
        .r12 = state->r12, .r13 = state->r13, .r14 = state->r14, .r15 = state->r15,
        .rdi = state->rdi, .rsi = state->rsi, .rbp = state->rbp, .rbx = state->rbx,
        .rdx = state->rdx, .rax = state->rax, .rcx = state->rcx,
        .rsp = state->rsp, .rip = state->rip, .rflags = state->rflags,
        .cs = state->cs, .ss = state->ss,
        .old_blocked = blocked, .blocked = blocked,
        .floats = floats_address,
        .error_code = problem.error_code,
        .exception = problem.exception,
        .bad_address = problem.address,
        .signal = signal,
        .info = { 0, problem.reason, 0, problem.address, problem.address >> 32 },
    };
    if (thread()->signal_stack_flags & STACK_OFF_MEANWHILE) {
        thread()->signal_stack_size = 0; // it comes back with the frame
        thread()->signal_stack_flags = 0;
    }
    give_floats(floats_address);

    state->rip = action->function;
    state->rsp = address;
    state->rdi = signal;
    state->rsi = (uint64_t) &frame->signal;
    state->rdx = (uint64_t) &frame->flags;
    state->rax = 0;
    state->rflags = INTERRUPTS_ON;
    return true;
}

static bool is_repeated(int64_t call) {
    // read, write, readv, writev, wait4, locks, futex, and those of sockets
    return call == 72 || call == 73 || call == 0 || call == 1 || call == 19 || call == 20 || call == 61 || call == 202
        || (call >= 42 && call <= 47) || call == 288;
}

// It runs as soon as the program does. What else has to wait until it is done?
static void start_function(int signal, uint64_t old_blocked) {
    struct LinuxAction* action = &program()->actions[signal - 1];
    uint64_t bit = SIGNAL_BIT(signal);

    tasks_current()->signals_blocked = (old_blocked | action->blocked | (action->flags & FLAG_NOT_BLOCKED ? 0 : bit)) & ~NEVER_BLOCKED;
    if (action->flags & FLAG_ONCE) {
        action->function = ACTION_NORMAL;
        __atomic_and_fetch(&whole_program()->signals_caught, ~bit, __ATOMIC_SEQ_CST);
    }
}

void linux_run_signals(struct CpuState* state, int64_t call) {
    struct Task* task = tasks_current();
    struct Task* whole = whole_program();
    uint64_t signals = (task->signals_waiting | whole->signals_for_any) & ~task->signals_blocked;
    uint64_t old_blocked = thread()->has_old_blocked ? thread()->old_blocked : task->signals_blocked;

    if (signals == 0) {
        return;
    }
    thread()->has_old_blocked = false;

    // one at a time: the others come as soon as the program runs again
    int signal = __builtin_ctzll(signals) + 1;
    uint64_t bit = SIGNAL_BIT(signal);
    struct LinuxAction* action = &program()->actions[signal - 1];
    __atomic_and_fetch(task->signals_waiting & bit ? &task->signals_waiting : &whole->signals_for_any, ~bit, __ATOMIC_SEQ_CST);

    if (!(whole->signals_caught & bit)) {
        task->signals_blocked = old_blocked;
        if (PAUSE_SIGNALS & ~whole->signals_ignored & bit) {
            tasks_pause(signal);
            if (task->is_stop_wanted) {
                program_stop();
            }
        } else if (!((whole->signals_ignored | HARMLESS_SIGNALS) & bit)) {
            give_up(signal);
        }
        return;
    }

    // "syscall" is two bytes long, so this does it once more afterwards
    if ((action->flags & FLAG_RESTART) && (int64_t) state->rax == LINUX_INTERRUPTED && is_repeated(call)) {
        state->rip -= 2;
        state->rax = call;
    }
    if (!make_frame(state, signal, old_blocked, (struct Problem) { 0 })) {
        give_up(SIGNAL_BAD_ADDRESS);
    }
    start_function(signal, old_blocked);
}

bool linux_catch_problem(struct CpuState* state, int signal, int reason, uint64_t address) {
    uint64_t blocked = tasks_current()->signals_blocked;
    struct Problem problem = { reason, address, state->error_code, state->exception };

    // it can't go on without the function, so blocking doesn't help
    if (!(whole_program()->signals_caught & ~blocked & SIGNAL_BIT(signal)) || !make_frame(state, signal, blocked, problem)) {
        return false;
    }
    start_function(signal, blocked);
    return true;
}

int64_t linux_end_signal(struct CpuState* state) {
    uint64_t address = state->rsp - 8; // the function took the return address
    struct SignalFrame frame;

    if (!user_memory_check(address, sizeof(frame), false)) {
        give_up(SIGNAL_BAD_ADDRESS);
    }
    memcpy(&frame, (const void*) address, sizeof(frame));
    // the program could have changed all of this
    if (frame.rip >= HIGHEST_ADDRESS || frame.rsp >= HIGHEST_ADDRESS || !take_floats(frame.floats)) {
        give_up(SIGNAL_BAD_ADDRESS);
    }

    state->r8 = frame.r8;
    state->r9 = frame.r9;
    state->r10 = frame.r10;
    state->r11 = frame.r11;
    state->r12 = frame.r12;
    state->r13 = frame.r13;
    state->r14 = frame.r14;
    state->r15 = frame.r15;
    state->rdi = frame.rdi;
    state->rsi = frame.rsi;
    state->rbp = frame.rbp;
    state->rbx = frame.rbx;
    state->rdx = frame.rdx;
    state->rcx = frame.rcx;
    state->rsp = frame.rsp;
    state->rip = frame.rip;
    state->rflags = (frame.rflags & SAFE_FLAGS) | INTERRUPTS_ON;
    tasks_current()->signals_blocked = frame.blocked & ~NEVER_BLOCKED;
    if (!is_on_other_stack(frame.rsp) && (frame.stack.flags & STACK_IS_OFF || frame.stack.size >= SMALLEST_STACK)) {
        thread()->signal_stack = frame.stack.start;
        thread()->signal_stack_size = frame.stack.flags & STACK_IS_OFF ? 0 : frame.stack.size;
        thread()->signal_stack_flags = frame.stack.flags & STACK_OFF_MEANWHILE;
    }
    return frame.rax;
}
