#pragma once

#include <stdint.h>

// Start counting time. Call after interrupts_init().
void timer_init();

// Milliseconds since timer_init().
uint64_t timer_ms();

// Rest until something happens, at most about a millisecond.
void timer_rest();
