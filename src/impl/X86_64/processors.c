#include "processors.h"
#include "acpi.h"
#include "gdt.h"
#include "interrupts.h"
#include "keyboard.h"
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
#define SEND_INTERRUPT 0x4000 // plus its number
#define SEND_BUSY (1 << 12)

#define APIC_BASE_REGISTER 0x1B
#define APIC_IS_ON (1 << 11)
#define APIC_IS_NEW_KIND (1 << 10) // x2APIC, which isn't used through memory

// The I/O APIC: write which register you want, then use the other address.
#define IO_APIC_REGISTER 0
#define IO_APIC_VALUE (0x10 / 4)
#define IO_APIC_VERSION 1
#define IO_APIC_FIRST_LINE 0x10 // two registers for each line
#define LINE_IS_LOW (1 << 13)
#define LINE_IS_LEVEL (1 << 15)
#define UNCACHED_START 0xC0000000 // see main.asm

#define TIMER_IRQ 0
#define KEYBOARD_IRQ 1
#define MOUSE_IRQ 12

#define TIMER_VECTOR 0x40
#define FORGET_VECTOR 0x41
#define WAKE_VECTOR 0x42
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
static uint8_t ids[MAX_PROCESSORS]; // for sending them something
static volatile int num_forgetting = 0; // that were asked and haven't done it yet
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

uint64_t* processors_page_table_of(int number) {
    return page_tables[number];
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

extern void processor_timer_entry(struct InterruptFrame* frame); // in exceptions.asm, calls this:

void processor_timer_tick(struct CpuState* state) {
    APIC[APIC_END] = 0;
    tasks_tick(state);
}

__attribute__((interrupt))
static void ignore(struct InterruptFrame* frame) {
    (void) frame;
}

__attribute__((interrupt))
static void look_again(struct InterruptFrame* frame) {
    (void) frame;
    APIC[APIC_END] = 0;
}

__attribute__((interrupt))
static void forget_pages(struct InterruptFrame* frame) {
    uint64_t cr3;

    (void) frame;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
    __atomic_sub_fetch(&num_forgetting, 1, __ATOMIC_SEQ_CST);
    APIC[APIC_END] = 0;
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

void processors_wake(int number) {
    if (number != processors_current()) {
        send(ids[number], SEND_INTERRUPT | WAKE_VECTOR);
    }
}

// Waiting here is safe: a processor that waits for the lock still gets interrupts.
void processors_forget_pages(uint32_t numbers) {
    for (int i = 0; i < count; i++) {
        if (numbers >> i & 1) {
            __atomic_add_fetch(&num_forgetting, 1, __ATOMIC_SEQ_CST);
            send(ids[i], SEND_INTERRUPT | FORGET_VECTOR);
        }
    }
    while (num_forgetting > 0) {
        __asm__ volatile ("pause");
    }
}

void processors_stop_others() {
    if (count > 1) {
        send(0, SEND_STOP_ALL);
    }
}

// ---- Interrupts from devices ----
// The old interrupt controller (PIC) is from when PCs had one processor. With
// more, interrupts from it can get lost, and then the clock and keyboard stop.

static void end_interrupt() {
    APIC[APIC_END] = 0;
}

static void write_line(volatile uint32_t* io_apic, const struct AcpiMachine* machine, uint8_t irq, uint8_t processor) {
    uint32_t place = IO_APIC_FIRST_LINE + 2 * machine->irqs[irq].line;
    uint32_t value = interrupts_irq_vector(irq);

    if (machine->irqs[irq].is_low) {
        value |= LINE_IS_LOW;
    }
    if (machine->irqs[irq].is_level) {
        value |= LINE_IS_LEVEL;
    }

    // this line is switched on by the last one
    io_apic[IO_APIC_REGISTER] = place + 1;
    io_apic[IO_APIC_VALUE] = (uint32_t) processor << 24;
    io_apic[IO_APIC_REGISTER] = place;
    io_apic[IO_APIC_VALUE] = value;
}

// Let the I/O APIC send the clock, keyboard and mouse to this processor. The network
// card and disks don't use interrupts. False if that isn't possible.
static bool use_io_apic(const struct AcpiMachine* machine) {
    volatile uint32_t* io_apic = (volatile uint32_t*) (uint64_t) machine->io_apic;

    if (machine->io_apic < UNCACHED_START || machine->io_apic % 16 != 0) {
        return false;
    }

    io_apic[IO_APIC_REGISTER] = IO_APIC_VERSION;
    uint32_t last_line = io_apic[IO_APIC_VALUE] >> 16 & 0xFF;
    if (machine->irqs[TIMER_IRQ].line > last_line || machine->irqs[KEYBOARD_IRQ].line > last_line) {
        return false;
    }

    uint8_t own_id = APIC[APIC_ID] >> 24;
    interrupts_disable();
    interrupts_replace_controller(end_interrupt);
    APIC[APIC_LINE0] = 1 << 16; // off: this is where the PIC is connected
    write_line(io_apic, machine, TIMER_IRQ, own_id);
    write_line(io_apic, machine, KEYBOARD_IRQ, own_id);
    if (machine->irqs[MOUSE_IRQ].line <= last_line) {
        write_line(io_apic, machine, MOUSE_IRQ, own_id);
    }
    keyboard_forget(); // a key pressed during the change could block the rest
    interrupts_enable();
    return true;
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

    // in 16-bit mode, it only reaches a table in the first 4 GB
    if (table == NULL || stack == NULL || spare == NULL || (uint64_t) table > UINT32_MAX) {
        return false;
    }

    // Everything of the kernel is shared, but each has its own program.
    memcpy(table, page_table_l4, PAGE_SIZE);
    page_tables[number] = table;
    ids[number] = id;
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
    struct AcpiMachine machine;

    if (!acpi_find(&machine) || machine.num_processors < 2 || !has_apic()) {
        return;
    }

    interrupts_set_processor_handler(TIMER_VECTOR, processor_timer_entry);
    interrupts_set_processor_handler(FALSE_VECTOR, ignore);
    interrupts_set_processor_handler(FORGET_VECTOR, forget_pages);
    interrupts_set_processor_handler(WAKE_VECTOR, look_again);
    APIC[APIC_LINE0] = 0x700; // keep getting interrupts from the PIC for now
    APIC[APIC_LINE1] = 0x400;
    APIC[APIC_ENABLE] = 0x100 | FALSE_VECTOR;
    APIC[APIC_LINE0] = 0x700; // can only be switched on once it is enabled
    APIC[APIC_LINE1] = 0x400;
    measure_timer();
    if (!use_io_apic(&machine)) {
        return;
    }

    // borrow this memory for a moment
    memcpy(saved, (void*) START, PAGE_SIZE);
    memcpy((void*) START, start_processor, start_processor_end - start_processor);

    uint8_t own_id = APIC[APIC_ID] >> 24;
    ids[0] = own_id;
    for (int i = 0; i < machine.num_processors; i++) {
        // If one doesn't start, stop here: it could still wake up later, and
        // use what is meant for the next one.
        if (machine.processors[i] != own_id && !start_one(machine.processors[i])) {
            return;
        }
    }

    memcpy((void*) START, saved, PAGE_SIZE);
}
