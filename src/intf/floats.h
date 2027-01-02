#pragma once

#include <stdbool.h>
#include <stdint.h>

// The registers for numbers with a point, which are also used to calculate many numbers at
// once (SSE, and AVX on processors that have it). The kernel never uses them, so they only
// have to be saved when switching tasks, and for signals.

#define FLOATS_SIZE 832
#define FLOATS_ALIGNMENT 64

void floats_init_processor(); // the first processor decides what all of them use
bool floats_have_avx();

// Call for new ones, and before the first floats_save. Every register is empty.
void floats_clear(uint8_t floats[FLOATS_SIZE]);

// Of the current task
void floats_save(uint8_t floats[FLOATS_SIZE]);

// A program could have changed these, so this also corrects what the processor doesn't accept.
// Without AVX in them, those registers are emptied.
void floats_load_unsafe(uint8_t floats[FLOATS_SIZE], bool has_avx);
