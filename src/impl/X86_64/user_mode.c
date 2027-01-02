#include "user_mode.h"
#include "gdt.h"
#include "interrupts.h"

extern void system_call_entry(); // in exceptions.asm
extern void linux_call_entry();

#define EFER 0xC0000080
#define EFER_HAS_SYSCALL (1 << 0)
#define SYSCALL_SEGMENTS 0xC0000081
#define SYSCALL_ADDRESS 0xC0000082
#define SYSCALL_CLEAR_FLAGS 0xC0000084
#define THREAD_POINTER 0xC0000100 // the base of fs
#define OTHER_GS 0xC0000102 // what swapgs exchanges with the base of gs

#define KERNEL_CODE 0x08 // the data segment must come after it

// Interrupts, single steps, the direction, and others that the kernel doesn't
// expect to be on
#define FLAGS_TO_CLEAR 0x47700

static void write_register(uint32_t number, uint64_t value) {
    __asm__ volatile ("wrmsr" : : "c"(number), "a"((uint32_t) value), "d"((uint32_t) (value >> 32)) : "memory");
}

static uint64_t read_register(uint32_t number) {
    uint32_t low, high;
    __asm__ volatile ("rdmsr" : "=a"(low), "=d"(high) : "c"(number));
    return (uint64_t) high << 32 | low;
}

void user_mode_init() {
    interrupts_set_system_call_handler((uint64_t) system_call_entry);
    user_mode_init_processor();
}

void user_mode_init_processor() {
    // Allow floating point (SSE). The kernel never uses it, so it only
    // has to be saved when switching tasks (task_switch.asm).
    uint64_t cr0;
    uint64_t cr4;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %0, %%cr0" : : "r"((cr0 & ~(1ull << 2)) | 1 << 1));
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4 | 1 << 9 | 1 << 10));

    // what Linux programs use instead of "int 0x80"
    write_register(SYSCALL_SEGMENTS, (uint64_t) KERNEL_CODE << 32);
    write_register(SYSCALL_ADDRESS, (uint64_t) linux_call_entry);
    write_register(SYSCALL_CLEAR_FLAGS, FLAGS_TO_CLEAR);
    write_register(OTHER_GS, gdt_get_task_state());
    write_register(EFER, read_register(EFER) | EFER_HAS_SYSCALL);
}

void user_mode_set_thread_pointer(uint64_t address) {
    write_register(THREAD_POINTER, address);
}
