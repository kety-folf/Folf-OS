#include "timer.h"
#include "acpi.h"
#include "boot_info.h"
#include "interrupts.h"
#include "port.h"
#include "cpu_state.h"
#include "sound.h"
#include "speaker.h"
#include "tasks.h"
#include "text_screen.h"
#include "usb.h"

#define TIMER_IRQ 0
#define TIMER_DATA 0x40
#define TIMER_COMMAND 0x43
#define TIMER_FREQUENCY 1193182 // Hz, the same on every PC
#define TICKS_PER_SECOND 1000

// The other one is called HPET
#define OTHER_TIMER_SETTINGS (0x10 / 8)
#define OTHER_TIMER_REPLACES (1 << 1)

static volatile uint64_t ticks = 0; // only the first processor gets this interrupt

extern void timer_entry(struct InterruptFrame* frame); // in exceptions.asm, calls this:

void timer_tick(struct CpuState* state) {
    ticks++;
    speaker_tick();
    sound_tick();
    text_screen_tick();
    usb_tick();
    interrupts_end_irq(TIMER_IRQ);
    tasks_tick(state);
}

// UEFI may have used a newer timer that took the place of this one.
static void stop_other_timer() {
    volatile uint64_t* other = (volatile uint64_t*) acpi_find_other_timer();

    if (other != NULL) {
        other[OTHER_TIMER_SETTINGS] &= ~(uint64_t) OTHER_TIMER_REPLACES;
    }
}

void timer_init() {
    uint16_t divider = TIMER_FREQUENCY / TICKS_PER_SECOND;

    if (boot_info_get_screen(NULL)) {
        stop_other_timer();
    }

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
