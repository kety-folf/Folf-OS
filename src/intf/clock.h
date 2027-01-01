#pragma once

#include <stdint.h>

// The date and time, from the clock in the PC that also runs while it is off.

// Call after timer_init().
void clock_init();

// Milliseconds since the start of 1970, in whatever time zone that clock has.
uint64_t clock_ms();

// Seconds since the start of 1970. The month and day count from 1.
uint64_t clock_from_date(uint32_t year, uint32_t month, uint32_t day, uint32_t hour, uint32_t minute, uint32_t second);
