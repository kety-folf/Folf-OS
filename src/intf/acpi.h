#pragma once

#include "processors.h"

#include <stdbool.h>
#include <stdint.h>

#define NUM_OLD_IRQS 16

// What the BIOS's tables say about the processors and their interrupts.
struct AcpiMachine {
    int num_processors;
    uint8_t processors[MAX_PROCESSORS]; // the ID of each

    // The I/O APIC, which sends interrupts from devices to processors. 0 if
    // there is none.
    uint32_t io_apic;

    // Which of its lines each old IRQ number is on, and how that line works.
    struct {
        uint32_t line;
        bool is_low; // on when the line is low, instead of high
        bool is_level; // on for as long as the line is, instead of when it changes
    } irqs[NUM_OLD_IRQS];
};

// False if there are no such tables.
bool acpi_find(struct AcpiMachine* machine);

// Where the registers of the newer timer (HPET) are, or 0 if there is none
uint64_t acpi_find_other_timer();

// How to switch the computer off: write these values to these ports.
struct AcpiPowerOff {
    uint16_t ports[2]; // the second can be 0, for none
    uint8_t values[2];
    uint16_t enable_port; // write this first, unless it is 0
    uint8_t enable_value;
};

// False if this computer doesn't say how, or only in a way we don't know.
bool acpi_find_power_off(struct AcpiPowerOff* power_off);
