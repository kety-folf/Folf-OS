#pragma once

#include "cpu_state.h"
#include "floats.h"
#include "location.h"

#include <stdbool.h>
#include <stdint.h>

// Lets several things run at once, by quickly switching between them. Task 0 is
// the kernel's own (startup and the shell); each other one runs a program.
//
// With several processors, that many programs really run at once. Only one
// processor at a time runs kernel code (see processors.h).
//
// A program can be interrupted at any time, but the kernel can't: it only
// switches where it calls tasks_yield or timer_rest. So kernel code never has
// to worry about another task changing something halfway.

#define MAX_TASKS 96
#define TASK_NAME_SIZE 24

struct OpenFile; // see open_files.c
struct Game; // see game.c
struct LinuxProgram; // see linux_program.h
struct LinuxThread;
struct Console; // see console.h
struct Stream;
struct Identity; // see streams.h

enum TaskState {
    TASK_FREE,
    TASK_READY,
    TASK_RUNNING,
    TASK_RESTING, // until rest_end
    TASK_ENDED, // until the shell has told the user
};

struct Task {
    uint8_t float_registers[FLOATS_SIZE] __attribute__((aligned(FLOATS_ALIGNMENT)));
    volatile enum TaskState state;
    uint64_t stack_pointer; // while another task runs
    uint64_t stack_bottom;
    uint64_t stack_top;
    void (*run)();
    uint64_t rest_end;
    int processor; // where it runs, or ran last

    uint32_t id; // never used again, unlike its number
    uint64_t started; // ms
    uint64_t work; // how long it ran, also its threads (see cpu_cycles)

    struct Console* console; // where it prints

    // A program that has a session of its own doesn't belong to a window, like a server.
    // When the window closes it goes on without one. It can still use a window that it was
    // given, and then that is its console until it is done.
    bool is_detached;
    struct Console* own_console; // meanwhile, or NULL
    bool wants_all_keys; // also arrows and such, when it reads what is typed
    bool wants_control_keys; // Ctrl and a letter, except C and Z
    bool wants_stop_keys; // also C and Z, which then do nothing else
    bool wants_clicks; // of the mouse
    bool wants_right_clicks;
    bool wants_wheel;
    bool wants_drops; // of files
    bool wants_held; // where the mouse goes with its button down
    bool wants_to_close; // the window itself, because something isn't saved yet
    bool hides_cursor;
    uint32_t screen_size; // of what it showed last, or 0 (see app_screen.c)
    struct Location folder;
    uint8_t color;
    uint64_t user_memory; // while another task runs
    uint64_t thread_pointer; // see user_mode.h

    const struct Identity* identity; // of a service, or NULL (see permissions.h)
    bool is_system; // the command line of a window, not a program

    // A program can have several threads: tasks that run at the same time in the same
    // memory. The first one stands for the whole program. It has everything that belongs
    // to the program, is the only one that others see, and stays until the rest is gone.
    struct Task* program; // the first one, or NULL if this is the first one
    int num_threads; // besides the first one
    bool had_threads;
    bool is_ending; // how it ends can't change any more
    bool is_replacing; // it becomes another program, so only the other threads end

    // A paused program does nothing until it gets SIGNAL_CONTINUE. Its parent can ask about
    // both, and hears of each only once.
    volatile bool is_paused;
    volatile int pause_signal; // or 0 if the parent knows
    volatile bool is_continue_new;
    bool was_paused; // so its screen may have to be drawn again

    // Programs that belong together, such as those joined with "|". Ctrl+C stops all
    // of them, and each can read what is typed. 0 for a command line.
    int group;
    struct Task* parent; // the program that started it, or NULL for a command line
    int job; // what the command line waits for, or 0 if it wasn't started there
    bool is_quiet; // don't say how it ended
    struct Task* last_reader; // who got the keys before Ctrl+Z

    // Instead of the keyboard and the screen, or NULL
    struct Stream* input;
    struct Stream* output;
    bool had_end; // it was told that there is no more input
    struct Stream* command_output; // what the kernel itself prints, for commands

    // Signals, with a bit for each. Only Linux programs can choose what they do; they
    // stop all others. The keyboard interrupt uses these too.
    volatile uint64_t signals_waiting; // for this thread
    volatile uint64_t signals_blocked;
    volatile uint64_t signals_for_any; // the rest only counts for the whole program
    volatile uint64_t signals_caught;
    volatile uint64_t signals_ignored;
    volatile int signal; // the one that ended it
    uint64_t alarm_at; // when to get a signal, or 0
    uint64_t alarm_every; // and then again after this time, or 0

    // the rest is for program.c
    char name[TASK_NAME_SIZE];
    volatile bool is_stop_wanted;
    bool is_background;
    int ending;
    int exit_code;
    uint64_t start;
    uint64_t stack;
    uint64_t argc;
    uint64_t argv;
    uint64_t heap_end;
    struct OpenFile* files;
    struct Game* game; // NULL if it isn't one
    struct LinuxProgram* linux_program; // NULL if it isn't a Linux program
    struct LinuxThread* linux_thread;
};

// Call after paging_protect_kernel().
void tasks_init();

struct Task* tasks_current();
struct Task* tasks_get(int number);
int tasks_number(const struct Task* task);

// The first thread of a program, which has everything that belongs to all of them.
static inline struct Task* tasks_program(const struct Task* task) {
    return task->program != NULL ? task->program : (struct Task*) task;
}

static inline struct Console* tasks_console(const struct Task* task) {
    return task->own_console != NULL ? task->own_console : task->console;
}

// Can they find each other? Programs of other windows are none of a program's business.
static inline bool tasks_are_near(const struct Task* a, const struct Task* b) {
    return a->identity == b->identity && (tasks_console(a) == tasks_console(b) || tasks_program(a)->is_detached || tasks_program(b)->is_detached);
}

// Get an unused task, or NULL. It starts at tasks_start, in the same folder and
// on the same console.
struct Task* tasks_new();
void tasks_start(struct Task* task, void (*run)());

// End the current task. It must be freed by another one, unless it is a thread.
__attribute__((noreturn)) void tasks_end();
void tasks_free(struct Task* task);

// Let other tasks run. tasks_rest also saves power if they have nothing to do.
void tasks_yield();
void tasks_rest();
void tasks_rest_for(uint32_t ms);

// Called on each processor for every tick of its timer.
void tasks_tick(struct CpuState* state);

// End the rest of a task early.
void tasks_wake(struct Task* task);

// For processors after the first: run programs forever.
__attribute__((noreturn)) void tasks_run_idle();

// Only one task on each console gets what is typed. This is about the current
// console.
void tasks_set_foreground(struct Task* task);
struct Task* tasks_foreground();

// Is the current task in the group that gets what is typed?
bool tasks_is_foreground();
bool tasks_is_same_group(const struct Task* a, const struct Task* b);

// The program that was started first, if programs started each other.
const struct Task* tasks_first(const struct Task* task);
int tasks_count_free();

// How long a processor had nothing to do, and how fast the clock for that is.
uint64_t tasks_resting_cycles(int processor);
uint64_t tasks_cycles_per_ms();

// How many tasks had something to do, on average in the last 1, 5 or 15 minutes (0 to 2). In
// hundredths.
uint32_t tasks_load(int which);

uint32_t tasks_started(); // ever
uint64_t tasks_memory(const struct Task* task); // its number, for user_memory.h

// Should the current task stop waiting, because it must end or got a signal? If its program
// is paused, this only answers when it goes on.
bool tasks_is_interrupted();

// Ask for a program to end. For a Linux program that is a signal, which it may catch
// or ignore. This can be used in interrupts.
#define SIGNAL_HANG_UP 1 // the terminal is gone
#define SIGNAL_INTERRUPT 2 // Ctrl+C
#define SIGNAL_KILL 9 // always works
#define SIGNAL_PIPE 13
#define SIGNAL_ALARM 14
#define SIGNAL_TERMINATE 15
#define SIGNAL_CHILD 17
#define SIGNAL_CONTINUE 18
#define SIGNAL_PAUSE 19 // always works
#define SIGNAL_PAUSE_KEY 20 // Ctrl+Z
#define SIGNAL_WINDOW 28 // it has another size
#define SIGNAL_BIT(signal) (1ull << ((signal) - 1))

// Child, continue, urgent and window changes do nothing unless a program asks.
#define HARMLESS_SIGNALS (SIGNAL_BIT(17) | SIGNAL_BIT(18) | SIGNAL_BIT(23) | SIGNAL_BIT(28))

// These make it pause. The last two are for programs in the background that use the terminal.
#define PAUSE_SIGNALS (SIGNAL_BIT(19) | SIGNAL_BIT(20) | SIGNAL_BIT(21) | SIGNAL_BIT(22))
void tasks_interrupt(struct Task* task, int signal);
void tasks_interrupt_thread(struct Task* task, int signal); // only this one may catch it
void tasks_stop_threads(struct Task* program); // all except the first one
void tasks_interrupt_group(const struct Task* task, int signal);

// Pause the program of the current task, and wait here while it is paused. Use these only
// where the kernel has nothing that other programs could need.
void tasks_pause(int signal);
void tasks_wait_if_paused();

// This one runs as soon as it can, before all others. NULL for none.
void tasks_set_urgent(struct Task* task);

// Is this in a page that is only there to notice a full stack?
bool tasks_is_guard(uint64_t address);
