#include "x25519.h"
#include "string.h"

#pragma GCC optimize("O2")

typedef unsigned __int128 uint128_t;

// A number modulo 2^255 - 19, in 5 parts of 51 bits, smallest first. The parts
// may be a little bigger, so that adding doesn't need to carry each time.
typedef uint64_t Number[5];

#define PART_MASK ((1ull << 51) - 1)

static void add(Number result, const Number a, const Number b) {
    for (int i = 0; i < 5; i++) {
        result[i] = a[i] + b[i];
    }
}

// Adds twice the modulus first, so that nothing goes below zero.
static void subtract(Number result, const Number a, const Number b) {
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

static void multiply(Number result, const Number a, const Number b) {
    uint128_t parts[5] = { 0 };

    for (int i = 0; i < 5; i++) {
        for (int j = 0; j < 5; j++) {
            uint64_t factor = i + j >= 5 ? b[j] * 19 : b[j];
            parts[(i + j) % 5] += (uint128_t) a[i] * factor;
        }
    }
    carry(result, parts);
}

static void multiply_small(Number result, const Number a, uint32_t b) {
    uint128_t parts[5];

    for (int i = 0; i < 5; i++) {
        parts[i] = (uint128_t) a[i] * b;
    }
    carry(result, parts);
}

// 1 / a is a to the power 2^255 - 21. In binary that is all ones, except for
// bits 2 and 4.
static void invert(Number result, const Number a) {
    Number power = { 1 };

    for (int i = 254; i >= 0; i--) {
        multiply(power, power, power);
        if (i != 2 && i != 4) {
            multiply(power, power, a);
        }
    }
    memcpy(result, power, sizeof(Number));
}

// Swap if the bit is 1, without a difference that others could measure.
static void swap(Number a, Number b, uint64_t bit) {
    uint64_t mask = -bit;

    for (int i = 0; i < 5; i++) {
        uint64_t difference = (a[i] ^ b[i]) & mask;
        a[i] ^= difference;
        b[i] ^= difference;
    }
}

static void read_number(Number result, const uint8_t data[X25519_SIZE]) {
    memset(result, 0, sizeof(Number));
    for (int bit = 0; bit < 255; bit++) {
        result[bit / 51] |= (uint64_t) (data[bit / 8] >> (bit % 8) & 1) << (bit % 51);
    }
}

static void write_number(uint8_t data[X25519_SIZE], const Number number) {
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
    swap(n, less, over);

    memset(data, 0, X25519_SIZE);
    for (int bit = 0; bit < 255; bit++) {
        data[bit / 8] |= (n[bit / 51] >> (bit % 51) & 1) << (bit % 8);
    }
}

// The steps and names are those of RFC 7748, section 5.
void x25519_secret(const uint8_t private_key[X25519_SIZE], const uint8_t their_public_key[X25519_SIZE], uint8_t secret[X25519_SIZE]) {
    uint8_t k[X25519_SIZE];
    Number x1, x2 = { 1 }, z2 = { 0 }, x3, z3 = { 1 };
    Number a, aa, b, bb, e, c, d, da, cb, t;
    uint64_t last_bit = 0;

    memcpy(k, private_key, sizeof(k));
    k[0] &= 248;
    k[31] = (k[31] & 127) | 64;
    read_number(x1, their_public_key);
    memcpy(x3, x1, sizeof(x3));

    for (int i = 254; i >= 0; i--) {
        uint64_t bit = k[i / 8] >> (i % 8) & 1;

        swap(x2, x3, bit ^ last_bit);
        swap(z2, z3, bit ^ last_bit);
        last_bit = bit;

        add(a, x2, z2);
        multiply(aa, a, a);
        subtract(b, x2, z2);
        multiply(bb, b, b);
        subtract(e, aa, bb);
        add(c, x3, z3);
        subtract(d, x3, z3);
        multiply(da, d, a);
        multiply(cb, c, b);

        add(t, da, cb);
        multiply(x3, t, t);
        subtract(t, da, cb);
        multiply(t, t, t);
        multiply(z3, x1, t);
        multiply(x2, aa, bb);
        multiply_small(t, e, 121665);
        add(t, aa, t);
        multiply(z2, e, t);
    }
    swap(x2, x3, last_bit);
    swap(z2, z3, last_bit);

    invert(z2, z2);
    multiply(x2, x2, z2);
    write_number(secret, x2);
    memset(k, 0, sizeof(k));
}

void x25519_public_key(const uint8_t private_key[X25519_SIZE], uint8_t public_key[X25519_SIZE]) {
    static const uint8_t start[X25519_SIZE] = { 9 };

    x25519_secret(private_key, start, public_key);
}
