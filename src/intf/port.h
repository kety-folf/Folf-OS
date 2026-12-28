#pragma once

#include <stdint.h>

// Read and write the CPU's I/O ports, which is how we talk to the
// keyboard controller, the interrupt controller and the VGA cursor.

static inline void port_write(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t port_read(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
