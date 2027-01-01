#include "timer.h"
#include "interrupts.h"
#include "port.h"
#include "cpu_state.h"
#include "speaker.h"
#include "tasks.h"

#define TIMER_IRQ 0
#define TIMER_DATA 0x40
#define TIMER_COMMAND 0x43
#define TIMER_FREQUENCY 1193182 // Hz, the same on every PC
#define TICKS_PER_SECOND 1000

static volatile uint64_t ticks = 0; // only the first processor gets this interrupt

extern void timer_entry(struct InterruptFrame* frame); // in exceptions.asm, calls this:

void timer_tick(struct CpuState* state) {
    ticks++;
    speaker_tick();
    interrupts_end_irq(TIMER_IRQ);
    tasks_tick(state);
}

void timer_init() {
    uint16_t divider = TIMER_FREQUENCY / TICKS_PER_SECOND;

    port_write(TIMER_COMMAND, 0x34); // channel 0, repeat forever
    port_write(TIMER_DATA, divider & 0xFF);
    port_write(TIMER_DATA, divider >> 8);

    interrupts_set_irq_handler(TIMER_IRQ, timer_entry);
}

uint64_t timer_ms() {
    return ticks;
}

void timer_rest() {
    tasks_rest();
}
