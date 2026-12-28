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
