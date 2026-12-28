#pragma once

#include <stdint.h>

// Let programs use the parts of the CPU they need. Call after crash_init().
void user_mode_init();
void user_mode_init_processor(); // for the others

// Start a program that is already in memory. See enter_user.asm.
__attribute__((noreturn)) void user_enter(uint64_t start, uint64_t stack, uint64_t argc, uint64_t argv);
