#pragma once

#include <stdint.h>

// Start counting time. Call after interrupts_init().
void timer_init();

// Milliseconds since timer_init().
uint64_t timer_ms();

// Let other tasks run, for at least until the next millisecond. Use this in
// every loop that waits for something.
void timer_rest();
