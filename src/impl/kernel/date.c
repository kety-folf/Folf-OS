#include "clock.h"

#include <stdbool.h>

static bool is_leap_year(uint32_t year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

uint64_t clock_from_date(uint32_t year, uint32_t month, uint32_t day, uint32_t hour, uint32_t minute, uint32_t second) {
    static const uint16_t days_before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    uint64_t days = days_before[month - 1] + day - 1;

    for (uint32_t i = 1970; i < year; i++) {
        days += is_leap_year(i) ? 366 : 365;
    }
    if (month > 2 && is_leap_year(year)) {
        days++;
    }

    return ((days * 24 + hour) * 60 + minute) * 60 + second;
}
