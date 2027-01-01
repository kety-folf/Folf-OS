#pragma once

#include <stdint.h>

// The date and time, from the clock in the PC that also runs while it is off.

// Call after timer_init().
void clock_init();

// Milliseconds since the start of 1970, in whatever time zone that clock has.
uint64_t clock_ms();

// Seconds since the start of 1970. The month and day count from 1.
uint64_t clock_from_date(uint32_t year, uint32_t month, uint32_t day, uint32_t hour, uint32_t minute, uint32_t second);

// The other way around
struct ClockDate {
    uint32_t year, month, day, hour, minute, second;
    uint32_t week_day; // 0 is Sunday
};
void clock_to_date(uint64_t seconds, struct ClockDate* date);

// Write milliseconds since the start of 1970 for people: "Sat 2 Jan 2027  01:55"
#define CLOCK_TEXT_SIZE 24
void clock_to_text(uint64_t ms, char text[CLOCK_TEXT_SIZE]);

// The same without the day of the week: " 2 Jan 2027  01:55". Always as long.
void clock_to_short_text(uint64_t seconds, char text[CLOCK_TEXT_SIZE]);
