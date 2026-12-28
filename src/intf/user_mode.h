#pragma once

#include <stdint.h>

// Let programs use the parts of the CPU they need. Call after crash_init().
void user_mode_init();

// Run a program that is already in memory. Returns the value given to
// user_leave. See enter_user.asm.
int user_enter(uint64_t start, uint64_t stack, uint64_t argc, uint64_t argv);

// Stop the program that is running. Only call this from code that the program
// got into: a system call, an exception or an interrupt.
__attribute__((noreturn)) void user_leave(int value);
