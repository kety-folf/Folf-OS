#include "number25519.h"
#include "string.h"

// Secure connections and signatures spend all their time here.
#pragma GCC optimize("O2")

typedef unsigned __int128 uint128_t;

#define PART_MASK ((1ull << 51) - 1)

void number_add(Number result, const Number a, const Number b) {
    for (int i = 0; i < 5; i++) {
        result[i] = a[i] + b[i];
    }
}

// This adds twice the modulus first, so that nothing goes below zero.
void number_subtract(Number result, const Number a, const Number b) {
    for (int i = 0; i < 5; i++) {
        result[i] = a[i] + (i == 0 ? 0xFFFFFFFFFFFDA : 0xFFFFFFFFFFFFE) - b[i];
    }
}

// Move what doesn't fit in each part to the next. What goes over the top
// counts 19 times at the bottom.
static void carry(Number result, uint128_t parts[5]) {
    for (int i = 0; i < 4; i++) {
        parts[i + 1] += parts[i] >> 51;
        result[i] = (uint64_t) parts[i] & PART_MASK;
    }
    result[4] = (uint64_t) parts[4] & PART_MASK;

    uint128_t low = (uint128_t) result[0] + (parts[4] >> 51) * 19;
    result[0] = (uint64_t) low & PART_MASK;
    result[1] += (uint64_t) (low >> 51);
}

void number_multiply(Number result, const Number a, const Number b) {
    uint128_t parts[5] = { 0 };

    for (int i = 0; i < 5; i++) {
        for (int j = 0; j < 5; j++) {
            uint64_t factor = i + j >= 5 ? b[j] * 19 : b[j];
            parts[(i + j) % 5] += (uint128_t) a[i] * factor;
        }
    }
    carry(result, parts);
}

void number_multiply_small(Number result, const Number a, uint32_t b) {
    uint128_t parts[5];

    for (int i = 0; i < 5; i++) {
        parts[i] = (uint128_t) a[i] * b;
    }
    carry(result, parts);
}

void number_power(Number result, const Number a, int bits, uint32_t zeros) {
    Number power = { 1 };

    for (int i = bits - 1; i >= 0; i--) {
        number_multiply(power, power, power);
        if (i >= 32 || !(zeros >> i & 1)) {
            number_multiply(power, power, a);
        }
    }
    memcpy(result, power, sizeof(Number));
}

// 1 / a is a to the power 2^255 - 21.
void number_invert(Number result, const Number a) {
    number_power(result, a, 255, 1 << 2 | 1 << 4);
}

void number_swap(Number a, Number b, uint64_t bit) {
    uint64_t mask = -bit;

    for (int i = 0; i < 5; i++) {
        uint64_t difference = (a[i] ^ b[i]) & mask;
        a[i] ^= difference;
        b[i] ^= difference;
    }
}

void number_read(Number result, const uint8_t data[NUMBER_SIZE]) {
    memset(result, 0, sizeof(Number));
    for (int bit = 0; bit < 255; bit++) {
        result[bit / 51] |= (uint64_t) (data[bit / 8] >> (bit % 8) & 1) << (bit % 51);
    }
}

void number_write(uint8_t data[NUMBER_SIZE], const Number number) {
    Number n;
    Number less;

    memcpy(n, number, sizeof(n));
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < 5; i++) {
            uint64_t over = n[i] >> 51;
            n[i] &= PART_MASK;
            n[(i + 1) % 5] += i == 4 ? over * 19 : over;
        }
    }

    // subtract the modulus if it is at least that: add 19 and look at bit 255
    uint64_t over = 19;
    for (int i = 0; i < 5; i++) {
        less[i] = n[i] + over;
        over = less[i] >> 51;
        less[i] &= PART_MASK;
    }
    number_swap(n, less, over);

    memset(data, 0, NUMBER_SIZE);
    for (int bit = 0; bit < 255; bit++) {
        data[bit / 8] |= (n[bit / 51] >> (bit % 51) & 1) << (bit % 8);
    }
}
