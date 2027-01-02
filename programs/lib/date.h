#pragma once

#include "folf.h"

// The date and time of the clock in the PC. This needs a newer Folf-OS than 2.9.

// The kernel has the same struct (see src/intf/clock.h).
struct Date {
    uint32_t year, month, day, hour, minute, second; // the month and day count from 1
    uint32_t week_day; // 0 is Sunday
};

bool date_now(struct Date* date); // false if this Folf-OS is too old
