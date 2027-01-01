#pragma once

#include <stdbool.h>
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

// Set the handler for a CPU exception (0-31), written in assembly. It can use
// the spare stack from gdt_init().
void interrupts_set_exception_handler(uint8_t exception, uint64_t address, bool use_spare_stack);

// Set the handler for "int 0x80", the only one programs can use themselves.
void interrupts_set_system_call_handler(uint64_t address);

// For processors after the first: use the same handlers.
void interrupts_init_processor();

// Stop using the old interrupt controller (PIC). From now on, the same handlers
// are called by another one, and end tells it that an interrupt was handled.
void interrupts_replace_controller(void (*end)());
uint8_t interrupts_irq_vector(uint8_t irq);

// Set the handler for an interrupt that a processor gives to itself.
void interrupts_set_processor_handler(uint8_t vector, InterruptHandler handler);

// Let interrupts happen, once the handlers are ready.
void interrupts_enable();

// Stop them for a moment. Returns whether they were on.
bool interrupts_disable();

// Keep back everything from devices, even while interrupts are on, until
// interrupts_release. Nothing may move to another processor meanwhile.
void interrupts_hold();
void interrupts_release();

// Every IRQ handler must call this when it is done.
void interrupts_end_irq(uint8_t irq);
