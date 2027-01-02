#include "gdt.h"
#include "processors.h"

// Mostly unused in 64-bit mode, but it holds the spare stacks. The second one of
// privilege_stacks is never used by the CPU; linux_call_entry borrows the third.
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

#define FIRST_TASK_STATE 6 // in the list below

static uint8_t spare_stack[8192] __attribute__((aligned(16)));
static struct TaskState task_states[MAX_PROCESSORS];

static uint64_t gdt[FIRST_TASK_STATE + 2 * MAX_PROCESSORS] = {
    0,
    1ull << 43 | 1ull << 44 | 1ull << 47 | 1ull << 53, // code, as in main.asm
    1ull << 41 | 1ull << 44 | 1ull << 47, // data, which syscall wants to be here
    0,
    1ull << 41 | 1ull << 44 | 3ull << 45 | 1ull << 47, // data for programs
    1ull << 43 | 1ull << 44 | 3ull << 45 | 1ull << 47 | 1ull << 53, // code for programs
    // then a task state for each processor, which takes two places
};

void gdt_init() {
    gdt_init_processor(0, (uint64_t) spare_stack + sizeof(spare_stack));
}

void gdt_init_processor(int number, uint64_t spare_stack_top) {
    struct TaskState* state = &task_states[number];
    uint64_t address = (uint64_t) state;
    uint64_t limit = sizeof(*state) - 1;
    int place = FIRST_TASK_STATE + 2 * number;

    state->spare_stacks[0] = spare_stack_top;
    state->io_map = sizeof(*state);

    gdt[place] = limit | (address & 0xFFFFFF) << 16 | 0x89ull << 40 | ((address >> 24) & 0xFF) << 56;
    gdt[place + 1] = address >> 32;

    struct GdtPointer pointer = {
        .limit = sizeof(gdt) - 1,
        .base = (uint64_t) gdt,
    };
    __asm__ volatile ("lgdt %0" : : "m"(pointer) : "memory");
    __asm__ volatile ("ltr %w0" : : "r"(place * 8) : "memory");
}

int gdt_get_processor() {
    uint16_t selector;
    __asm__ volatile ("str %0" : "=r"(selector));

    // 0 until gdt_init
    return selector == 0 ? 0 : (selector / 8 - FIRST_TASK_STATE) / 2;
}

uint64_t gdt_get_task_state() {
    return (uint64_t) &task_states[gdt_get_processor()];
}

void gdt_set_kernel_stack(uint64_t stack_top) {
    task_states[gdt_get_processor()].privilege_stacks[0] = stack_top;
}
