#include "tasks.h"
#include "console.h"
#include "cpu_info.h"
#include "crash.h"
#include "gdt.h"
#include "interrupts.h"
#include "layout.h"
#include "linux_calls.h"
#include "pages.h"
#include "paging.h"
#include "print.h"
#include "processors.h"
#include "program.h"
#include "string.h"
#include "timer.h"
#include "user_memory.h"
#include "user_mode.h"

#include <stddef.h>

#define PAGE 4096
#define STACK_SIZE (8 * PAGE)
#define PAUSE_REST 10 // ms
#define TICKS_PER_TURN 10 // how long a program may run before the next one

// Each has one more page below it that can't be used, to notice when it is full.
struct Stack {
    uint8_t guard[PAGE];
    uint8_t space[STACK_SIZE];
};

extern void task_switch(uint64_t* old_stack, uint64_t new_stack, uint8_t* old_floats, const uint8_t* new_floats);

static struct Task tasks[MAX_TASKS];
static struct Task* volatile urgent = NULL;

// What each processor is doing. When there is nothing, it runs its own idle
// task, which only rests.
struct Processor {
    struct Task* current; // NULL until it is ready
    struct Task idle;
    int ticks_left;
    uint64_t since; // when it was last written down what the current task did
    volatile bool is_waking; // it rests, but was told that there is something to do
};
static struct Processor processors[MAX_PROCESSORS];
static uint64_t first_cycles;
static uint64_t first_ms;
static uint8_t first_idle_stack[2 * PAGE] __attribute__((aligned(16)));

static struct Processor* this_processor() {
    return &processors[processors_current()];
}

struct Task* tasks_current() {
    return this_processor()->current;
}

struct Location* location_current() {
    return &tasks_program(tasks_current())->folder;
}

struct Task* tasks_get(int number) {
    return &tasks[number];
}

// The memory of a program that runs now is only known to its processor.
uint64_t tasks_memory(const struct Task* task) {
    return task->state == TASK_RUNNING ? user_memory_of_processor(task->processor) : task->user_memory;
}

int tasks_number(const struct Task* task) {
    return task - tasks;
}

// ---- Switching ----

// Write down how long the current task has run. The clocks of two processors can differ a
// little, so never count backwards.
static void count_work(struct Processor* processor) {
    uint64_t now = cpu_cycles();

    if (now > processor->since) {
        tasks_program(processor->current)->work += now - processor->since;
    }
    processor->since = now;
}

uint64_t tasks_resting_cycles(int number) {
    const struct Processor* processor = &processors[number];
    uint64_t now = cpu_cycles();
    bool is_resting = processor->current == &processor->idle && now > processor->since;

    return processor->idle.work + (is_resting ? now - processor->since : 0);
}

uint64_t tasks_cycles_per_ms() {
    uint64_t time = timer_ms() - first_ms;

    return time > 0 ? (cpu_cycles() - first_cycles) / time : 0;
}

// Interrupts must be off, so that nothing sees a task that is half switched.
static void switch_to(struct Task* next) {
    struct Processor* processor = this_processor();
    struct Task* old = processor->current;

    count_work(processor);
    next->state = TASK_RUNNING;
    next->processor = processors_current();
    processor->ticks_left = TICKS_PER_TURN;
    if (next == old) {
        return;
    }

    old->user_memory = user_memory_switch(next->user_memory);
    gdt_set_kernel_stack(next->stack_top);
    user_mode_set_thread_pointer(next->thread_pointer);
    processor->current = next;
    task_switch(&old->stack_pointer, next->stack_pointer, old->float_registers, next->float_registers);
}

static bool can_run(const struct Task* task) {
    return task->state == TASK_READY || (task->state == TASK_RESTING && timer_ms() >= task->rest_end);
}

// Everyone gets a turn: start looking after the last one that was chosen.
static struct Task* find_next() {
    static int last = 0;

    if (urgent != NULL && can_run(urgent)) {
        return urgent;
    }
    for (int i = 1; i <= MAX_TASKS; i++) {
        int number = (last + i) % MAX_TASKS;

        if (can_run(&tasks[number])) {
            last = number;
            return &tasks[number];
        }
    }

    return NULL;
}

// The state of the current task must be set first.
static void run_next() {
    bool were_enabled = interrupts_disable();
    struct Task* next = find_next();

    switch_to(next != NULL ? next : &this_processor()->idle);
    if (were_enabled) {
        interrupts_enable();
    }
}

void tasks_yield() {
    // off already, so that this can't be chosen before run_next
    tasks_current()->state = TASK_READY;
    run_next();
}

void tasks_rest_for(uint32_t ms) {
    struct Task* task = tasks_current();

    if (task == NULL) {
        __asm__ volatile ("hlt");
        return;
    }

    task->rest_end = timer_ms() + ms;
    task->state = TASK_RESTING;
    run_next();
}

void tasks_rest() {
    tasks_rest_for(1);
}

void tasks_wake(struct Task* task) {
    task->rest_end = 0;
    for (int i = 0; i < processors_count(); i++) {
        if (processors[i].current == &processors[i].idle && !processors[i].is_waking) {
            processors[i].is_waking = true; // the next task gets another one
            processors_wake(i);
            return;
        }
    }
}

// Rest until there is something to run. This has its own stack, because another
// processor may continue the task that ran here before.
__attribute__((noreturn))
static void idle() {
    while (1) {
        bool is_needed = false;
        processors[processors_current()].is_waking = false;

        // look without the lock first, to not bother the others
        for (int i = 0; i < MAX_TASKS; i++) {
            is_needed |= can_run(&tasks[i]);
        }

        if (is_needed) {
            kernel_lock();
            run_next();
            kernel_unlock();
        } else {
            __asm__ volatile ("sti; hlt");
        }
    }
}

// The first processor's idle task starts with the lock, like any other.
static void run_first_idle() {
    kernel_unlock();
    interrupts_enable();
    idle();
}

void tasks_run_idle() {
    struct Processor* processor = this_processor();

    processor->idle.state = TASK_RUNNING;
    processor->idle.stack_top = 0; // never used by programs
    processor->since = cpu_cycles();
    processor->current = &processor->idle;
    interrupts_enable();
    idle();
}

// ---- How busy it is ----

#define LOAD_TIME 5000
#define LOAD_ONE 2048

static uint32_t loads[3];
static uint64_t next_load = LOAD_TIME;

static void count_load() {
    // what stays of the old value after 5 s, so that it is the average of 1, 5 and 15 min
    static const uint32_t kept[3] = { 1884, 2014, 2037 };
    uint32_t count = 0;

    next_load += LOAD_TIME;
    for (int i = 1; i < MAX_TASKS; i++) {
        count += tasks[i].state == TASK_RUNNING || tasks[i].state == TASK_READY;
    }
    for (int i = 0; i < 3; i++) {
        loads[i] = (loads[i] * kept[i] + count * LOAD_ONE * (LOAD_ONE - kept[i])) / LOAD_ONE;
    }
}

uint32_t tasks_load(int which) {
    return loads[which] * 100 / LOAD_ONE;
}

// Without waiting, so that interrupts can use it too
static bool has_interruption() {
    struct Task* task = tasks_current();
    struct Task* program = tasks_program(task);

    if (program->alarm_at != 0 && timer_ms() >= program->alarm_at) {
        program->alarm_at = program->alarm_every != 0 ? timer_ms() + program->alarm_every : 0;
        tasks_interrupt(program, SIGNAL_ALARM);
    }
    return task->is_stop_wanted || ((task->signals_waiting | program->signals_for_any) & ~task->signals_blocked) != 0;
}

void tasks_tick(struct CpuState* state) {
    struct Processor* processor = this_processor();

    if (processors_current() == 0 && timer_ms() >= next_load) {
        count_load();
    }
    if (processor->current == NULL) {
        return;
    }
    if (processor->ticks_left > 0) {
        processor->ticks_left--;
    }
    bool is_urgent_waiting = urgent != NULL && can_run(urgent);
    if (!is_from_program(state->cs) || (processor->ticks_left > 0 && !has_interruption() && !tasks_program(processor->current)->is_paused && !is_urgent_waiting)) {
        return; // never interrupt the kernel
    }

    // if another processor has the lock, try again at the next tick
    if (!kernel_try_lock()) {
        return;
    }
    // after waiting, this may be another processor
    tasks_wait_if_paused();
    if (tasks_current()->is_stop_wanted) {
        program_stop();
    }
    if (tasks_current()->linux_program != NULL) {
        linux_run_signals(state, -1);
    }
    tasks_yield();
    kernel_unlock();
}

// ---- Starting and ending ----

static uint32_t last_id = 0;

uint32_t tasks_started() {
    return last_id;
}

static void prepare_stack(struct Task* task, void (*begin)()) {
    // what task_switch expects: six registers, then where to continue
    uint64_t* stack = (uint64_t*) task->stack_top - 8;

    memset(stack, 0, 8 * sizeof(uint64_t));
    stack[6] = (uint64_t) begin;
    task->stack_pointer = (uint64_t) stack;

    // the normal floating point settings, with every register empty
    *(uint16_t*) task->float_registers = 0x037F;
    *(uint32_t*) (task->float_registers + 24) = 0x1F80;
}

void tasks_init() {
    // these would make the kernel too big (see linker.ld)
    struct Stack* stacks = pages_alloc_low((MAX_TASKS - 1) * sizeof(struct Stack) / PAGE);

    if (stacks == NULL) {
        crash("There is not enough memory");
    }
    tasks[0].stack_bottom = (uint64_t) stack_bottom;
    tasks[0].stack_top = (uint64_t) stack_top;
    tasks[0].color = PRINT_COLOR_WHITE | PRINT_COLOR_BLACK << 4;
    memcpy(tasks[0].name, "shell", 6);
    tasks[0].console = console_main();
    console_main()->owner = &tasks[0];
    console_main()->foreground = &tasks[0];
    console_background()->owner = &tasks[0];
    console_background()->foreground = &tasks[0];

    for (int i = 1; i < MAX_TASKS; i++) {
        tasks[i].stack_bottom = (uint64_t) stacks[i - 1].space;
        tasks[i].stack_top = tasks[i].stack_bottom + STACK_SIZE;
        paging_forbid_page((uint64_t) stacks[i - 1].guard);
    }

    processors[0].idle.stack_top = (uint64_t) first_idle_stack + sizeof(first_idle_stack);
    prepare_stack(&processors[0].idle, run_first_idle);

    kernel_lock();
    tasks[0].state = TASK_RUNNING;
    processors[0].current = &tasks[0];
    processors[0].since = first_cycles = cpu_cycles();
    first_ms = timer_ms();
}

// Does a program still belong to a group or job that is named after this number?
static bool is_number_used(int number) {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_FREE && (tasks[i].group == number || tasks[i].job == number)) {
            return true;
        }
    }

    return false;
}

struct Task* tasks_new() {

    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = &tasks[i];

        if (task->state == TASK_FREE && !is_number_used(i)) {
            uint64_t bottom = task->stack_bottom;
            uint64_t top = task->stack_top;

            // also makes sure nothing is left from an earlier program
            memset(task, 0, sizeof(*task));
            task->stack_bottom = bottom;
            task->stack_top = top;
            task->id = ++last_id;
            return task;
        }
    }

    return NULL;
}

static void begin() {
    interrupts_enable(); // they are off while switching
    tasks_current()->run();
    tasks_end();
}

void tasks_start(struct Task* task, void (*run)()) {
    prepare_stack(task, begin);
    task->run = run;
    task->folder = *location_current();
    task->console = console_current();
    task->started = timer_ms();
    task->color = PRINT_COLOR_WHITE | PRINT_COLOR_BLACK << 4;
    task->state = TASK_READY;

    // Ctrl+C may have come just before this one was there (see tasks_interrupt_group).
    // It is meant for the whole group, so this one must get it too. Linux programs block
    // it while they make a copy, so it may still be waiting.
    if (task->program != NULL) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (task->program->is_stop_wanted) {
            task->is_stop_wanted = true;
        }
    } else if (task->parent != NULL) {
        uint64_t waiting = task->parent->signals_waiting | task->parent->signals_for_any;

        task->signals_waiting = waiting & SIGNAL_BIT(SIGNAL_INTERRUPT);
        if (task->parent->is_stop_wanted) {
            task->is_stop_wanted = true;
        }
    }
}

static bool is_running_here(const struct Task* task) {
    return task->program == NULL && task->console == console_current() && task->state != TASK_FREE && task->state != TASK_ENDED;
}

// Who gets the keys after a task has ended: the rest of its group, then the program
// that started it, then the command line.
static struct Task* find_next_foreground(const struct Task* ending) {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (&tasks[i] != ending && is_running_here(&tasks[i]) && tasks_is_same_group(&tasks[i], ending)) {
            return &tasks[i];
        }
    }
    for (struct Task* parent = ending->parent; parent != NULL; parent = parent->parent) {
        if (is_running_here(parent)) {
            return parent;
        }
    }
    return console_current()->owner;
}

void tasks_end() {
    interrupts_disable();
    if (tasks_foreground() == tasks_current()) {
        tasks_set_foreground(find_next_foreground(tasks_current()));
    }
    // Nobody waits for a thread. Others can only use its place once they have the lock,
    // and by then this processor runs something else.
    // For one without a window, there is nobody either.
    bool is_forgotten = tasks_current()->program != NULL || (tasks_current()->is_detached && tasks_current()->parent == NULL);
    tasks_current()->state = is_forgotten ? TASK_FREE : TASK_ENDED;
    run_next(); // nothing ever switches back
    __builtin_unreachable();
}

void tasks_free(struct Task* task) {
    task->state = TASK_FREE;
}

void tasks_set_foreground(struct Task* task) {
    console_current()->foreground = tasks_program(task);
}

struct Task* tasks_foreground() {
    return console_current()->foreground;
}

bool tasks_is_same_group(const struct Task* a, const struct Task* b) {
    a = tasks_program(a);
    b = tasks_program(b);
    return a == b || (a->group != 0 && a->group == b->group && tasks_console(a) == tasks_console(b));
}

bool tasks_is_foreground() {
    return tasks_is_same_group(tasks_current(), tasks_foreground());
}

void tasks_wait_if_paused() {
    struct Task* task = tasks_current();
    struct Task* program = tasks_program(task);

    while (program->is_paused && !task->is_stop_wanted) {
        tasks_rest_for(PAUSE_REST);
    }
}

bool tasks_is_interrupted() {
    tasks_wait_if_paused();
    return has_interruption();
}

const struct Task* tasks_first(const struct Task* task) {
    while (task->parent != NULL) {
        task = task->parent;
    }
    return task;
}

int tasks_count_free() {
    int count = 0;

    for (int i = 1; i < MAX_TASKS; i++) {
        count += tasks[i].state == TASK_FREE;
    }
    return count;
}

static bool is_thread_of(const struct Task* task, const struct Task* program) {
    return task->state != TASK_FREE && task->program == program;
}

void tasks_stop_threads(struct Task* program) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST); // see tasks_start
    for (int i = 1; i < MAX_TASKS; i++) {
        if (is_thread_of(&tasks[i], program)) {
            tasks[i].is_stop_wanted = true;
        }
    }
}

// A program was paused or goes on.
static void set_paused(struct Task* program, int signal) {
    if (program->is_paused == (signal != 0) || program->is_ending || program->is_stop_wanted) {
        return;
    }
    program->pause_signal = signal;
    program->is_continue_new = signal == 0;
    program->was_paused = true;
    program->is_paused = signal != 0;
    if (program->parent != NULL) {
        tasks_interrupt(program->parent, SIGNAL_CHILD);
    }
}

static void forget_signals(struct Task* program, uint64_t signals) {
    __atomic_and_fetch(&program->signals_for_any, ~signals, __ATOMIC_SEQ_CST);
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_FREE && tasks_program(&tasks[i]) == program) {
            __atomic_and_fetch(&tasks[i].signals_waiting, ~signals, __ATOMIC_SEQ_CST);
        }
    }
}

void tasks_pause(int signal) {
    set_paused(tasks_program(tasks_current()), signal);
    tasks_wait_if_paused();
}

// Send a signal to a program. thread is the one that gets it if it is caught, or NULL if
// all of them block it.
static void interrupt(struct Task* program, struct Task* thread, int signal) {
    uint64_t bit = SIGNAL_BIT(signal);

    if (program->is_system && (bit & PAUSE_SIGNALS)) {
        return; // it is a command line
    }
    if (signal == SIGNAL_CONTINUE) {
        forget_signals(program, PAUSE_SIGNALS);
        set_paused(program, 0); // also if it blocks or catches this
    } else if (bit & PAUSE_SIGNALS) {
        forget_signals(program, SIGNAL_BIT(SIGNAL_CONTINUE));
    }
    if (signal == SIGNAL_PAUSE) {
        set_paused(program, signal);
        return;
    }
    if (signal != SIGNAL_KILL) {
        bool is_blocked = thread == NULL || (thread->signals_blocked & bit);

        // a blocked one waits, because the program can still choose what it does
        if ((program->signals_ignored & bit) && !is_blocked) {
            return;
        }
        if ((program->signals_caught & bit) || is_blocked) {
            __atomic_or_fetch(thread != NULL ? &thread->signals_waiting : &program->signals_for_any, bit, __ATOMIC_SEQ_CST);
            return;
        }
        if (PAUSE_SIGNALS & bit) {
            set_paused(program, signal);
            return;
        }
        if (HARMLESS_SIGNALS & bit) {
            return;
        }
    }
    if (!program->is_stop_wanted && !program->is_ending) {
        program->signal = signal;
    }
    program->is_stop_wanted = true;
    tasks_stop_threads(program);
}

void tasks_interrupt(struct Task* task, int signal) {
    struct Task* program = tasks_program(task);
    struct Task* thread = program->signals_blocked & SIGNAL_BIT(signal) ? NULL : program;

    for (int i = 1; i < MAX_TASKS && thread == NULL; i++) {
        if (is_thread_of(&tasks[i], program) && !(tasks[i].signals_blocked & SIGNAL_BIT(signal))) {
            thread = &tasks[i];
        }
    }
    interrupt(program, thread, signal);
}

void tasks_interrupt_thread(struct Task* task, int signal) {
    interrupt(tasks_program(task), task, signal);
}

void tasks_interrupt_group(const struct Task* task, int signal) {
    // Another processor may be starting a program right now. If the first round misses
    // the new one, and it misses the stop, the second round finds it.
    for (int i = 0; i < 2 * MAX_TASKS; i++) {
        struct Task* other = &tasks[i % MAX_TASKS];

        if (i % MAX_TASKS != 0 && other->program == NULL && other->state != TASK_FREE && other->state != TASK_ENDED && tasks_is_same_group(other, task)) {
            tasks_interrupt(other, signal);
        }
    }
}

void tasks_set_urgent(struct Task* task) {
    urgent = task;
}

bool tasks_is_guard(uint64_t address) {
    for (int i = 0; i < MAX_TASKS; i++) {
        if (address < tasks[i].stack_bottom && address >= tasks[i].stack_bottom - PAGE) {
            return true;
        }
    }

    return false;
}
