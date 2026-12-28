#pragma once

#include <stdint.h>

// What the CPU pushes on the stack before it calls an interrupt handler.
struct InterruptFrame {
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
};

// Handlers must be declared with __attribute__((interrupt)).
typedef void (*InterruptHandler)(struct InterruptFrame* frame);

// Load the interrupt table and set up the interrupt controller, with every
// hardware interrupt (IRQ) switched off.
void interrupts_init();

// Set the handler for a hardware interrupt (0-15) and switch it on.
void interrupts_set_irq_handler(uint8_t irq, InterruptHandler handler);

// Let interrupts happen, once the handlers are ready.
void interrupts_enable();

// Every IRQ handler must call this when it is done.
void interrupts_end_irq(uint8_t irq);
