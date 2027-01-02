#pragma once

#include <stdbool.h>
#include <stdint.h>

// The CPU's registers when an exception or system call happened, in the order
// that exceptions.asm saves them.
struct CpuState {
    uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t exception;
    uint64_t error_code;
    uint64_t rip, cs, rflags, rsp, ss;
};

// Was a program running, and not the kernel?
static inline bool is_from_program(uint64_t cs) {
    return (cs & 3) == 3;
}

#define FLAG_INTERRUPTS (1 << 9) // in rflags: they are on
