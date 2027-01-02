#include "interrupts.h"
#include "port.h"

#define PIC1_COMMAND 0x20
#define PIC1_DATA 0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA 0xA1
#define PIC_END_OF_INTERRUPT 0x20

// Interrupts 0-31 are CPU exceptions, so hardware interrupts go after them.
#define IRQ_BASE 32
#define NUM_IRQS 16

struct IdtEntry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t reserved;
} __attribute__((packed));

struct IdtPointer {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct IdtEntry idt[256];
static void (*end_function)() = 0; // only after interrupts_replace_controller

static void set_entry(uint8_t vector, uint64_t address, uint8_t spare_stack) {
    idt[vector] = (struct IdtEntry) {
        .offset_low = address & 0xFFFF,
        .selector = 0x08, // gdt64.code_segment in main.asm
        .ist = spare_stack, // 0 for none
        .type = 0x8E, // present, ring 0, 64-bit interrupt gate
        .offset_middle = (address >> 16) & 0xFFFF,
        .offset_high = address >> 32,
    };
}

static void set_handler(uint8_t vector, InterruptHandler handler) {
    set_entry(vector, (uint64_t) handler, 0);
}

// The interrupt controller can raise a false ("spurious") IRQ 7 or 15 even
// when they are switched off. Those must be ignored, not acknowledged.
__attribute__((interrupt))
static void ignore_irq(struct InterruptFrame* frame) {
    (void) frame;
}

void interrupts_init_processor() {
    struct IdtPointer pointer = {
        .limit = sizeof(idt) - 1,
        .base = (uint64_t) idt,
    };
    __asm__ volatile ("lidt %0" : : "m"(pointer) : "memory");
}

void interrupts_set_processor_handler(uint8_t vector, InterruptHandler handler) {
    set_handler(vector, handler);
}

void interrupts_init() {
    for (uint8_t irq = 0; irq < NUM_IRQS; irq++) {
        set_handler(IRQ_BASE + irq, ignore_irq);
    }

    interrupts_init_processor();

    // By default IRQs 0-7 use the same numbers as CPU exceptions 8-15, so
    // restart both controllers with new numbers.
    port_write(PIC1_COMMAND, 0x11); // start setup
    port_write(PIC2_COMMAND, 0x11);
    port_write(PIC1_DATA, IRQ_BASE);
    port_write(PIC2_DATA, IRQ_BASE + 8);
    port_write(PIC1_DATA, 1 << 2); // second controller is on IRQ 2
    port_write(PIC2_DATA, 2);
    port_write(PIC1_DATA, 0x01); // 8086 mode
    port_write(PIC2_DATA, 0x01);

    // switch every IRQ off until it has a handler
    port_write(PIC1_DATA, 0xFF);
    port_write(PIC2_DATA, 0xFF);
}

void interrupts_set_irq_handler(uint8_t irq, InterruptHandler handler) {
    set_handler(IRQ_BASE + irq, handler);

    if (irq < 8) {
        port_write(PIC1_DATA, port_read(PIC1_DATA) & ~(1 << irq));
    } else {
        port_write(PIC2_DATA, port_read(PIC2_DATA) & ~(1 << (irq - 8)));
        port_write(PIC1_DATA, port_read(PIC1_DATA) & ~(1 << 2));
    }
}

void interrupts_set_exception_handler(uint8_t exception, uint64_t address, bool use_spare_stack) {
    set_entry(exception, address, use_spare_stack ? 1 : 0);
}

void interrupts_set_system_call_handler(uint64_t address) {
    set_entry(0x80, address, 0);
    idt[0x80].type = 0xEE; // allowed from ring 3
}

void interrupts_replace_controller(void (*end)()) {
    port_write(PIC1_DATA, 0xFF);
    port_write(PIC2_DATA, 0xFF);
    end_function = end;
}

uint8_t interrupts_irq_vector(uint8_t irq) {
    return IRQ_BASE + irq;
}

void interrupts_enable() {
    __asm__ volatile ("sti" : : : "memory");
}

void interrupts_end_irq(uint8_t irq) {
    if (end_function != 0) {
        end_function();
        return;
    }
    if (irq >= 8) {
        port_write(PIC2_COMMAND, PIC_END_OF_INTERRUPT);
    }

    port_write(PIC1_COMMAND, PIC_END_OF_INTERRUPT);
}

static uint8_t held_irqs[2];

static void set_priority(uint64_t priority) {
    __asm__ volatile ("mov %0, %%cr8" : : "r"(priority) : "memory");
}

void interrupts_hold() {
    held_irqs[0] = port_read(PIC1_DATA);
    held_irqs[1] = port_read(PIC2_DATA);
    port_write(PIC1_DATA, 0xFF);
    port_write(PIC2_DATA, 0xFF);
    set_priority(15); // the same for a local APIC: nothing is important enough
}

void interrupts_release() {
    set_priority(0);
    port_write(PIC1_DATA, held_irqs[0]);
    port_write(PIC2_DATA, held_irqs[1]);
}

bool interrupts_disable() {
    uint64_t flags;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(flags) : : "memory");
    return flags & (1 << 9);
}
