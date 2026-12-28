#pragma once

#include <stdint.h>

// Network packets store numbers with the biggest byte first.

static inline uint16_t get16(const uint8_t* data) {
    return data[0] << 8 | data[1];
}

static inline uint32_t get32(const uint8_t* data) {
    return (uint32_t) get16(data) << 16 | get16(data + 2);
}

static inline void set16(uint8_t* data, uint16_t value) {
    data[0] = value >> 8;
    data[1] = value & 0xFF;
}

static inline void set32(uint8_t* data, uint32_t value) {
    set16(data, value >> 16);
    set16(data + 2, value & 0xFFFF);
}
