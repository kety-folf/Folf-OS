#include "bios.h"
#include "interrupts.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

#define START 0x8000ull // the same as in bios_call.asm
#define BORROWED_SIZE 0x2000 // the code, then the buffer, then the stack

extern uint8_t bios_call[];
extern uint8_t bios_call_end[];
extern uint8_t bios_call_registers[];

void bios_video(struct BiosRegisters* registers, void* buffer) {
    static uint8_t saved[BORROWED_SIZE];
    void* place = (void*) (START + (bios_call_registers - bios_call));

    // the BIOS may switch interrupts on, but it can't handle ours
    bool were_enabled = interrupts_disable();
    interrupts_hold();

    memcpy(saved, (void*) START, BORROWED_SIZE);
    memcpy((void*) START, bios_call, bios_call_end - bios_call);
    memcpy(place, registers, sizeof(*registers));
    if (buffer != NULL) {
        memcpy((void*) (uint64_t) BIOS_BUFFER, buffer, BIOS_BUFFER_SIZE);
    }

    ((void (*)()) START)();

    memcpy(registers, place, sizeof(*registers));
    if (buffer != NULL) {
        memcpy(buffer, (void*) (uint64_t) BIOS_BUFFER, BIOS_BUFFER_SIZE);
    }
    memcpy((void*) START, saved, BORROWED_SIZE);

    interrupts_release();
    if (were_enabled) {
        interrupts_enable();
    }
}
