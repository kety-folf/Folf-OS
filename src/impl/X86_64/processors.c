#include "processors.h"
#include "acpi.h"
#include "gdt.h"
#include "interrupts.h"
#include "layout.h"
#include "pages.h"
#include "paging.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "user_mode.h"

#include <stddef.h>

// Each processor has its own interrupt controller, the local APIC. They all use
// the same address, but each one reaches its own.
#define APIC ((volatile uint32_t*) 0xFEE00000)
#define APIC_ID (0x20 / 4)
#define APIC_END (0xB0 / 4)
#define APIC_ENABLE (0xF0 / 4)
#define APIC_SEND (0x300 / 4)
#define APIC_SEND_TO (0x310 / 4)
#define APIC_TIMER (0x320 / 4)
#define APIC_LINE0 (0x350 / 4)
#define APIC_LINE1 (0x360 / 4)
#define APIC_TIMER_START (0x380 / 4)
#define APIC_TIMER_NOW (0x390 / 4)
#define APIC_TIMER_DIVIDER (0x3E0 / 4)

#define SEND_RESET 0x4500
#define SEND_START 0x4600 // plus the page to start at
#define SEND_STOP_ALL 0xC4400 // an NMI to all others, which can't be ignored
#define SEND_BUSY (1 << 12)

#define APIC_BASE_REGISTER 0x1B
#define APIC_IS_ON (1 << 11)
#define APIC_IS_NEW_KIND (1 << 10) // x2APIC, which isn't used through memory

#define TIMER_VECTOR 0x40
#define FALSE_VECTOR 0xFF

#define START 0x8000 // the same as in start_processor.asm
#define STACK_PAGES 4
#define SPARE_STACK_PAGES 2

extern uint8_t start_processor[];
extern uint8_t start_processor_end[];
extern uint8_t start_processor_table[];
extern uint8_t start_processor_stack[];
extern uint8_t start_processor_function[];

static uint64_t* page_tables[MAX_PROCESSORS] = { page_table_l4 };
static uint64_t spare_stacks[MAX_PROCESSORS];
static volatile int count = 1; // the last one that started adds itself
static uint32_t timer_speed; // APIC timer steps for each millisecond

int processors_count() {
    return count;
}

int processors_current() {
    return gdt_get_processor();
}

uint64_t* processors_page_table() {
    return page_tables[processors_current()];
}

// ---- The lock ----

// Like taking a number in a shop: everyone gets a turn in the order they came.
static uint32_t next_number = 0;
static uint32_t now_serving = 0;

void kernel_lock() {
    uint32_t number = __atomic_fetch_add(&next_number, 1, __ATOMIC_RELAXED);

    while (__atomic_load_n(&now_serving, __ATOMIC_ACQUIRE) != number) {
        __asm__ volatile ("pause");
    }
}

bool kernel_try_lock() {
    uint32_t number = __atomic_load_n(&now_serving, __ATOMIC_RELAXED);

    // only take a number if it would be our turn at once
    return __atomic_compare_exchange_n(&next_number, &number, number + 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void kernel_unlock() {
    __atomic_store_n(&now_serving, now_serving + 1, __ATOMIC_RELEASE);
}

// ---- Interrupts ----

__attribute__((interrupt))
static void apic_timer(struct InterruptFrame* frame) {
    APIC[APIC_END] = 0;
    tasks_tick((frame->cs & 3) == 3);
}

__attribute__((interrupt))
static void ignore(struct InterruptFrame* frame) {
    (void) frame;
}

static bool has_apic() {
    uint32_t a = 1, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(d & (1 << 9))) {
        return false;
    }

    uint32_t low, high;
    __asm__ volatile ("rdmsr" : "=a"(low), "=d"(high) : "c"(APIC_BASE_REGISTER));
    return (low & APIC_IS_ON) && !(low & APIC_IS_NEW_KIND) && (low & 0xFFFFF000) == (uint64_t) APIC && (high & 0xFFFFF) == 0;
}

static void send(uint8_t id, uint32_t message) {
    APIC[APIC_SEND_TO] = (uint32_t) id << 24;
    APIC[APIC_SEND] = message;
    while (APIC[APIC_SEND] & SEND_BUSY) {
        __asm__ volatile ("pause");
    }
}

void processors_stop_others() {
    if (count > 1) {
        send(0, SEND_STOP_ALL);
    }
}

// ---- Starting ----

// This is too early for timer_rest.
static void wait(uint64_t time) {
    uint64_t start = timer_ms();

    while (timer_ms() - start <= time) {
        __asm__ volatile ("hlt");
    }
}

// The first C code on a new processor.
__attribute__((noreturn))
static void begin() {
    int number = count;

    // the same settings as on the first processor
    gdt_init_processor(number, spare_stacks[number]);
    interrupts_init_processor();
    paging_init_processor();
    user_mode_init_processor();
    user_memory_init_processor();

    APIC[APIC_ENABLE] = 0x100 | FALSE_VECTOR;
    APIC[APIC_TIMER_DIVIDER] = 3; // 16
    APIC[APIC_TIMER] = 1 << 17 | TIMER_VECTOR; // again and again
    APIC[APIC_TIMER_START] = timer_speed;

    count = number + 1; // the first processor waits for this
    tasks_run_idle();
}

static void measure_timer() {
    APIC[APIC_TIMER_DIVIDER] = 3;
    APIC[APIC_TIMER] = 1 << 16; // off, but still counting
    wait(1); // until a new millisecond begins
    APIC[APIC_TIMER_START] = UINT32_MAX;
    wait(9); // the 10th tick ends it
    timer_speed = (UINT32_MAX - APIC[APIC_TIMER_NOW]) / 10;
    APIC[APIC_TIMER_START] = 0;
}

static void set_value(uint8_t* place, uint64_t value) {
    memcpy((void*) (START + (place - start_processor)), &value, sizeof(value));
}

static bool start_one(uint8_t id) {
    int number = count;
    uint64_t* table = pages_alloc(1);
    uint8_t* stack = pages_alloc(STACK_PAGES);
    uint8_t* spare = pages_alloc(SPARE_STACK_PAGES);

    if (table == NULL || stack == NULL || spare == NULL) {
        return false;
    }

    // Everything of the kernel is shared, but each has its own program.
    memcpy(table, page_table_l4, PAGE_SIZE);
    page_tables[number] = table;
    spare_stacks[number] = (uint64_t) spare + SPARE_STACK_PAGES * PAGE_SIZE;
    set_value(start_processor_table, (uint64_t) table);
    set_value(start_processor_stack, (uint64_t) stack + STACK_PAGES * PAGE_SIZE);
    set_value(start_processor_function, (uint64_t) begin);

    // Intel's way to do it. The second start is for old ones that miss the
    // first; others ignore it.
    send(id, SEND_RESET);
    wait(10);
    for (int i = 0; i < 2 && count == number; i++) {
        send(id, SEND_START | START / PAGE_SIZE);
        wait(1);
    }
    for (int i = 0; i < 200 && count == number; i++) {
        wait(1);
    }

    return count > number;
}

void processors_start() {
    static uint8_t saved[PAGE_SIZE];
    uint8_t ids[MAX_PROCESSORS];
    int found = acpi_find_processors(ids, MAX_PROCESSORS);

    if (found < 2 || !has_apic()) {
        return;
    }

    interrupts_set_processor_handler(TIMER_VECTOR, apic_timer);
    interrupts_set_processor_handler(FALSE_VECTOR, ignore);
    APIC[APIC_LINE0] = 0x700; // keep getting the timer and keyboard
    APIC[APIC_LINE1] = 0x400;
    APIC[APIC_ENABLE] = 0x100 | FALSE_VECTOR;
    APIC[APIC_LINE0] = 0x700; // can only be switched on once it is enabled
    APIC[APIC_LINE1] = 0x400;
    measure_timer();

    // borrow this memory for a moment
    memcpy(saved, (void*) START, PAGE_SIZE);
    memcpy((void*) START, start_processor, start_processor_end - start_processor);

    uint8_t own_id = APIC[APIC_ID] >> 24;
    for (int i = 0; i < found; i++) {
        // If one doesn't start, stop here: it could still wake up later, and
        // use what is meant for the next one.
        if (ids[i] != own_id && !start_one(ids[i])) {
            return;
        }
    }

    memcpy((void*) START, saved, PAGE_SIZE);
}
