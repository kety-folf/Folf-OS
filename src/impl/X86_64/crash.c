#include "crash.h"
#include "boot_info.h"
#include "console.h"
#include "cpu_state.h"
#include "desktop.h"
#include "gui.h"
#include "input.h"
#include "interrupts.h"
#include "layout.h"
#include "linux_calls.h"
#include "port.h"
#include "keyboard.h"
#include "usb.h"
#include "power.h"
#include "print.h"
#include "processors.h"
#include "tasks.h"
#include "program.h"
#include "sound.h"
#include "speaker.h"
#include "text_screen.h"
#include "user_memory.h"
#include "vga.h"

#include <stdbool.h>
#include <stddef.h>

#define NUM_EXCEPTIONS 32
#define EXCEPTION_NMI 2
#define EXCEPTION_DOUBLE_FAULT 8
#define EXCEPTION_PAGE_FAULT 14
#define EXCEPTION_MACHINE_CHECK 18
#define MAX_CALLS 12

extern const uint64_t exception_table[NUM_EXCEPTIONS];

static const char* const exception_names[NUM_EXCEPTIONS] = {
    [0] = "Divided by zero",
    [1] = "Debug",
    [2] = "Hardware problem (NMI)",
    [3] = "Breakpoint",
    [4] = "Overflow",
    [5] = "Out of bounds",
    [6] = "Invalid instruction",
    [7] = "Floating point is not available",
    [8] = "Double fault",
    [10] = "Invalid task state",
    [11] = "Segment not present",
    [12] = "Stack segment problem",
    [13] = "Not allowed (general protection fault)",
    [14] = "Bad memory address (page fault)",
    [16] = "Floating point problem",
    [17] = "Badly aligned address",
    [18] = "Hardware problem (machine check)",
    [19] = "Floating point problem",
};

static bool is_crashing = false;

static void print_hex(uint64_t value) {
    for (int i = 15; i >= 0; i--) {
        print_char("0123456789abcdef"[(value >> (4 * i)) & 15]);
    }
}

static void print_register(const char* name, uint64_t value) {
    print_str(name);
    print_str(" ");
    print_hex(value);
    print_str("  ");
}

static bool is_code(uint64_t address) {
    return address >= (uint64_t) kernel_start && address < (uint64_t) text_end;
}

static void print_place(uint64_t address) {
    uint64_t offset;
    const char* name = is_code(address) ? boot_info_find_function(address, &offset) : NULL;

    print_str("  ");
    print_hex(address);
    if (name != NULL) {
        print_str("  ");
        print_str(name);
        print_str(" + ");
        print_number(offset);
    }
    print_newline();
}

// Every function saves the old rbp and then points rbp at it, right below the
// address it returns to. Following those shows who called whom.
static void print_calls(uint64_t rbp) {
    const struct Task* task = tasks_current();
    uint64_t bottom = task != NULL ? task->stack_bottom : (uint64_t) stack_bottom;
    uint64_t top = task != NULL ? task->stack_top : (uint64_t) stack_top;

    for (int i = 0; i < MAX_CALLS; i++) {
        if (rbp < bottom || rbp > top - 16 || rbp % 8 != 0) {
            return;
        }

        const uint64_t* saved = (const uint64_t*) rbp;
        if (!is_code(saved[1])) {
            return;
        }

        // the return address may already belong to the next function
        print_place(saved[1] - 1);
        if (saved[0] <= rbp) {
            return;
        }
        rbp = saved[0];
    }
}

static void start_screen(const char* reason) {
    __asm__ volatile ("cli");

    // Give up if showing the crash also crashes. This also stops the other
    // processors, which come here because of processors_stop_others.
    if (__atomic_exchange_n(&is_crashing, true, __ATOMIC_SEQ_CST)) {
        while (1) {
            __asm__ volatile ("hlt");
        }
    }
    processors_stop_others();
    user_memory_switch(0); // it may cover what GRUB told us

    speaker_stop();
    sound_halt();
    console_start_crash();
    if (!gui_is_open()) {
        vga_end_game();
    }
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_RED);
    print_clear();
    print_str("Folf-OS crashed\n\n");
    print_str(reason);
    print_newline();
}

__attribute__((noreturn))
static void finish_screen() {
    print_str("\nPress any key to restart. ");
    desktop_show_crash();
    text_screen_update();

    // interrupts are off, so ask the keyboard directly
    keyboard_forget();
    keyboard_start_crash();
    while (1) {
        uint8_t status = port_read(0x64);

        usb_tick();
        if ((status & 1) && status != 0xFF) { // that would be no controller
            uint8_t data = port_read(0x60);
            bool is_from_mouse = status & 0x20;

            if (!is_from_mouse && !(data & 0x80)) {
                power_reboot();
            }
        }
    }
}

static void print_bad_address(const struct CpuState* state, uint64_t address) {
    print_str(state->error_code & 16 ? "Tried to run " : state->error_code & 2 ? "Tried to write to " : "Tried to read ");
    print_hex(address);
    print_str(address < 4096 ? " (a NULL pointer?)\n" : state->error_code & 1 ? " (protected)\n" : " (nothing there)\n");
}

// A Linux program can have a function for this, as a signal. Some languages turn it into their
// own kind of problem, and others only say more before they end.
static bool is_caught(struct CpuState* state, uint64_t address) {
    switch (state->exception) {
        case 0:
        case 16:
        case 19: return linux_catch_problem(state, 8, 1, state->rip);
        case 3: return linux_catch_problem(state, 5, 128, 0);
        case 6: return linux_catch_problem(state, 4, 2, state->rip);
        case 17: return linux_catch_problem(state, 7, 1, 0);
        case EXCEPTION_PAGE_FAULT: return linux_catch_problem(state, 11, state->error_code & 1 ? 2 : 1, address);
        default: return linux_catch_problem(state, 11, 128, 0);
    }
}

// Stop a program, but keep everything else running. This only comes back if nothing was
// wrong.
static void stop_program(struct CpuState* state, const char* name, uint64_t address) {
    struct Task* program = tasks_program(tasks_current());

    interrupts_enable();
    kernel_lock();
    // the last one is when somebody else was faster
    if (state->exception == EXCEPTION_PAGE_FAULT && (user_memory_keep_promise(address, state->error_code)
        || user_memory_is_fine(address, state->error_code))) {
        kernel_unlock();
        return;
    }
    if (program->is_ending) {
        program_stop(); // another thread was first
    }
    if (program->linux_program != NULL && is_caught(state, address)) {
        kernel_unlock();
        return;
    }
    program->signal = 11; // as on Linux
    if (program->linux_program != NULL && program->linux_program->session != 0) {
        program_crashed(); // it doesn't belong to this window, so another program tells the user
    }
    if (!tasks_is_foreground()) {
        input_make_room();
    }
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_start_line();
    print_str(tasks_current()->name);
    print_str(" crashed: ");
    print_str(name != NULL ? name : "Unknown problem");
    print_newline();
    if (state->exception == EXCEPTION_PAGE_FAULT) {
        print_bad_address(state, address);
    }
    print_str("It happened at ");
    print_hex(state->rip);
    print_newline();

    program_crashed();
}

// Another thread can remove memory while a call uses it. That is a mistake of the program,
// so it ends, but the call must finish first.
static bool is_lost_memory(const struct CpuState* state, uint64_t address) {
    if (state->exception != EXCEPTION_PAGE_FAULT || is_from_program(state->cs)) {
        return false;
    }
    if (state->rflags & FLAG_INTERRUPTS) {
        interrupts_enable(); // as before this, because a disk may be needed
    }
    // the last one is when another thread has just changed it
    if (tasks_current() != NULL && (user_memory_keep_promise(address, state->error_code & 2) || user_memory_is_fine(address, state->error_code))) {
        return true;
    }
    if (!user_memory_replace_lost(address)) {
        return false;
    }
    tasks_interrupt(tasks_current(), SIGNAL_KILL);
    return true;
}

void crash_from_exception(struct CpuState* state) {
    const char* name = state->exception < NUM_EXCEPTIONS ? exception_names[state->exception] : NULL;
    uint64_t address;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(address));

    // these three are never a program's fault
    bool is_hardware = state->exception == EXCEPTION_NMI || state->exception == EXCEPTION_DOUBLE_FAULT
        || state->exception == EXCEPTION_MACHINE_CHECK;
    if (is_from_program(state->cs) && !is_hardware) {
        stop_program(state, name, address);
        return;
    }
    if (is_lost_memory(state, address)) {
        return;
    }

    // With no stack left, the CPU can't report the page fault, so it reports a
    // double fault.
    bool is_stack_full = (state->exception == EXCEPTION_DOUBLE_FAULT || state->exception == EXCEPTION_PAGE_FAULT)
        && tasks_is_guard(address);

    start_screen(is_stack_full ? "Out of stack space (too many nested calls?)" : name != NULL ? name : "Unknown problem");

    if (state->exception == EXCEPTION_PAGE_FAULT && !is_stack_full) {
        print_bad_address(state, address);
    }

    print_str("\nWhere it happened, then what called it:\n");
    print_place(state->rip);
    print_calls(state->rbp);

    print_newline();
    print_register("rax", state->rax);
    print_register("rbx", state->rbx);
    print_register("rcx", state->rcx);
    print_newline();
    print_register("rdx", state->rdx);
    print_register("rsi", state->rsi);
    print_register("rdi", state->rdi);
    print_newline();
    print_register("rsp", state->rsp);
    print_register("rbp", state->rbp);
    print_register("err", state->error_code);
    print_newline();

    finish_screen();
}

void crash(const char* reason) {
    start_screen(reason);
    print_str("\nWhat called this:\n");
    print_calls((uint64_t) __builtin_frame_address(0));
    finish_screen();
}

void crash_init() {
    for (uint8_t i = 0; i < NUM_EXCEPTIONS; i++) {
        interrupts_set_exception_handler(i, exception_table[i], i == EXCEPTION_DOUBLE_FAULT);
    }
}
