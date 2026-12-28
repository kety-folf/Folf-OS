#include "user_mode.h"
#include "interrupts.h"

extern void system_call_entry(); // in exceptions.asm

void user_mode_init() {
    interrupts_set_system_call_handler((uint64_t) system_call_entry);

    // Allow floating point (SSE). The kernel never uses it, so there is
    // nothing to save when switching between the two.
    uint64_t cr0;
    uint64_t cr4;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %0, %%cr0" : : "r"((cr0 & ~(1ull << 2)) | 1 << 1));
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4 | 1 << 9 | 1 << 10));
}
