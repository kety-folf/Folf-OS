#pragma once

#include <stdint.h>

// Calculate with numbers modulo 2^255 - 19, for x25519.c and signature.c.
//
// A number has 5 parts of 51 bits, smallest first. The parts may be a little
// bigger, so that adding doesn't need to carry each time. Always multiply before
// adding or subtracting a third time.
typedef uint64_t Number[5];

#define NUMBER_SIZE 32

void number_read(Number result, const uint8_t data[NUMBER_SIZE]); // ignores the last bit
void number_write(uint8_t data[NUMBER_SIZE], const Number number);

void number_add(Number result, const Number a, const Number b);
void number_subtract(Number result, const Number a, const Number b);
void number_multiply(Number result, const Number a, const Number b);
void number_multiply_small(Number result, const Number a, uint32_t b);
void number_invert(Number result, const Number a); // 1 / a

// Raise to a power that has this many bits, all ones except for the given ones
// of the lowest 32.
void number_power(Number result, const Number a, int bits, uint32_t zeros);

// Swap if the bit is 1, without a difference that others could measure.
void number_swap(Number a, Number b, uint64_t bit);
