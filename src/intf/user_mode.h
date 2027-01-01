#pragma once

#include "cpu_state.h"

#include <stdint.h>

// Let programs use the parts of the CPU they need. Call after crash_init().
void user_mode_init();
void user_mode_init_processor(); // for the others

// Linux programs keep the address of what belongs to a thread in a register of its
// own (fs). Each task has one. It must be an address that programs can have.
void user_mode_set_thread_pointer(uint64_t address);

// Start a program that is already in memory. See enter_user.asm.
// The second one continues with all registers as they were; the state must be on the
// kernel's stack.
__attribute__((noreturn)) void user_continue(const struct CpuState* state);
__attribute__((noreturn)) void user_enter(uint64_t start, uint64_t stack, uint64_t argc, uint64_t argv);
