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

static inline void port_write_word(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint16_t port_read_word(uint16_t port) {
    uint16_t value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void port_write_long(uint16_t port, uint32_t value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint32_t port_read_long(uint16_t port) {
    uint32_t value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void port_write_words(uint16_t port, const void* data, uint64_t count) {
    __asm__ volatile ("rep outsw" : "+S"(data), "+c"(count) : "d"(port) : "memory");
}

static inline void port_read_words(uint16_t port, void* data, uint64_t count) {
    __asm__ volatile ("rep insw" : "+D"(data), "+c"(count) : "d"(port) : "memory");
}
