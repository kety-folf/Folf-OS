#include "tasks.h"
#include "console.h"
#include "gdt.h"
#include "interrupts.h"
#include "layout.h"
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
#define TICKS_PER_TURN 10 // how long a program may run before the next one

struct Stack {
    uint8_t guard[PAGE];
    uint8_t space[STACK_SIZE];
};

extern void task_switch(uint64_t* old_stack, uint64_t new_stack, uint8_t* old_floats, const uint8_t* new_floats);

static struct Stack stacks[MAX_TASKS - 1] __attribute__((aligned(PAGE)));
static struct Task tasks[MAX_TASKS];
static struct Task* volatile urgent = NULL;

// What each processor is doing. When there is nothing, it runs its own idle
// task, which only rests.
struct Processor {
    struct Task* current; // NULL until it is ready
    struct Task idle;
    int ticks_left;
};
static struct Processor processors[MAX_PROCESSORS];
static uint8_t first_idle_stack[2 * PAGE] __attribute__((aligned(16)));

static struct Processor* this_processor() {
    return &processors[processors_current()];
}

struct Task* tasks_current() {
    return this_processor()->current;
}

struct Location* location_current() {
    return &tasks_current()->folder;
}

struct Task* tasks_get(int number) {
    return &tasks[number];
}

int tasks_number(const struct Task* task) {
    return task - tasks;
}

// ---- Switching ----

// Interrupts must be off, so that nothing sees a task that is half switched.
static void switch_to(struct Task* next) {
    struct Processor* processor = this_processor();
    struct Task* old = processor->current;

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

void tasks_rest() {
    struct Task* task = tasks_current();

    if (task == NULL) {
        __asm__ volatile ("hlt");
        return;
    }

    task->rest_end = timer_ms() + 1;
    task->state = TASK_RESTING;
    run_next();
}

// Rest until there is something to run. This has its own stack, because another
// processor may continue the task that ran here before.
__attribute__((noreturn))
static void idle() {
    while (1) {
        bool is_needed = false;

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
    processor->current = &processor->idle;
    interrupts_enable();
    idle();
}

void tasks_tick(bool was_in_program) {
    struct Processor* processor = this_processor();

    if (processor->current == NULL) {
        return;
    }
    if (processor->ticks_left > 0) {
        processor->ticks_left--;
    }
    bool is_urgent_waiting = urgent != NULL && can_run(urgent);
    if (!was_in_program || (processor->ticks_left > 0 && !processor->current->is_stop_wanted && !is_urgent_waiting)) {
        return; // never interrupt the kernel
    }

    // if another processor has the lock, try again at the next tick
    if (!kernel_try_lock()) {
        return;
    }
    if (processor->current->is_stop_wanted) {
        program_stop();
    }
    tasks_yield();
    kernel_unlock();
}

// ---- Starting and ending ----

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
    tasks[0].stack_bottom = (uint64_t) stack_bottom;
    tasks[0].stack_top = (uint64_t) stack_top;
    tasks[0].color = PRINT_COLOR_WHITE | PRINT_COLOR_BLACK << 4;
    memcpy(tasks[0].name, "shell", 6);
    tasks[0].console = console_main();
    console_main()->owner = &tasks[0];
    console_main()->foreground = &tasks[0];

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
}

struct Task* tasks_new() {
    for (int i = 1; i < MAX_TASKS; i++) {
        struct Task* task = &tasks[i];

        if (task->state == TASK_FREE) {
            uint64_t bottom = task->stack_bottom;
            uint64_t top = task->stack_top;

            // also makes sure nothing is left from an earlier program
            memset(task, 0, sizeof(*task));
            task->stack_bottom = bottom;
            task->stack_top = top;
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
    task->color = PRINT_COLOR_WHITE | PRINT_COLOR_BLACK << 4;
    task->state = TASK_READY;
}

void tasks_end() {
    interrupts_disable();
    if (tasks_foreground() == tasks_current()) {
        tasks_set_foreground(console_current()->owner);
    }
    tasks_current()->state = TASK_ENDED;
    run_next(); // nothing ever switches back
    __builtin_unreachable();
}

void tasks_free(struct Task* task) {
    task->state = TASK_FREE;
}

void tasks_set_foreground(struct Task* task) {
    console_current()->foreground = task;
}

struct Task* tasks_foreground() {
    return console_current()->foreground;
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
