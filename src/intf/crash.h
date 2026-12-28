#pragma once

#include <stdint.h>

// The CPU's registers when something went wrong (see exceptions.asm).
struct CrashState {
    uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t exception;
    uint64_t error_code;
    uint64_t rip, cs, rflags, rsp, ss;
};

// Show the crash screen when the CPU reports a problem, instead of restarting.
// Call after interrupts_init().
void crash_init();

// Stop everything and show why. For problems the kernel finds by itself.
__attribute__((noreturn)) void crash(const char* reason);
