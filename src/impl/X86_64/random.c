#include "random.h"
#include "sha256.h"
#include "string.h"
#include "timer.h"

#include <stdbool.h>

static bool has_random_instruction() {
    uint32_t a = 1, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return c & (1 << 30);
}

static uint64_t read_cycles() {
    uint32_t low, high;
    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t) high << 32 | low;
}

void random_bytes(uint8_t* data, size_t size) {
    static uint64_t sources[8]; // keeps the last result too
    bool has_random = has_random_instruction();
    uint8_t hash[SHA256_SIZE];

    while (size > 0) {
        // older CPUs only have the exact time, which depends on the user
        sources[4] ^= read_cycles();
        sources[5] ^= timer_ms();
        for (int i = 6; has_random && i < 8; i++) {
            uint64_t value = 0;
            __asm__ volatile ("rdrand %0" : "+r"(value) : : "cc");
            sources[i] ^= value;
        }

        sha256(sources, sizeof(sources), hash);
        size_t length = size < SHA256_SIZE / 2 ? size : SHA256_SIZE / 2;
        memcpy(data, hash, length);
        memcpy(sources, hash + SHA256_SIZE / 2, SHA256_SIZE / 2); // not the part given away
        data += length;
        size -= length;
    }
}
