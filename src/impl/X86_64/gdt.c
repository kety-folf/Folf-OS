#include "gdt.h"

#include <stdint.h>

#define TASK_STATE_SELECTOR 0x10

// Mostly unused in 64-bit mode, but it holds the spare stacks.
struct TaskState {
    uint32_t reserved1;
    uint64_t privilege_stacks[3];
    uint64_t reserved2;
    uint64_t spare_stacks[7];
    uint64_t reserved3;
    uint16_t reserved4;
    uint16_t io_map;
} __attribute__((packed));

struct GdtPointer {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static uint8_t spare_stack[8192] __attribute__((aligned(16)));
struct TaskState task_state; // enter_user.asm sets privilege_stacks[0]

static uint64_t gdt[] = {
    0,
    1ull << 43 | 1ull << 44 | 1ull << 47 | 1ull << 53, // code, as in main.asm
    0, // the task state takes two places, filled in below
    0,
    1ull << 41 | 1ull << 44 | 3ull << 45 | 1ull << 47, // data for programs
    1ull << 43 | 1ull << 44 | 3ull << 45 | 1ull << 47 | 1ull << 53, // code for programs
};

void gdt_init() {
    uint64_t address = (uint64_t) &task_state;
    uint64_t limit = sizeof(task_state) - 1;

    task_state.spare_stacks[0] = (uint64_t) spare_stack + sizeof(spare_stack);
    task_state.io_map = sizeof(task_state);

    gdt[2] = limit | (address & 0xFFFFFF) << 16 | 0x89ull << 40 | ((address >> 24) & 0xFF) << 56;
    gdt[3] = address >> 32;

    struct GdtPointer pointer = {
        .limit = sizeof(gdt) - 1,
        .base = (uint64_t) gdt,
    };
    __asm__ volatile ("lgdt %0" : : "m"(pointer));
    __asm__ volatile ("ltr %w0" : : "r"(TASK_STATE_SELECTOR));
}
