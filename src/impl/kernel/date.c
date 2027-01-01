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

static char* add_number(char* to, uint32_t number, uint32_t digits) {
    for (uint32_t i = digits; i > 0; i--) {
        to[i - 1] = '0' + number % 10;
        number /= 10;
    }
    return to + digits;
}

static char* add_name(char* to, const char* names, uint32_t number) {
    for (int i = 0; i < 3; i++) {
        *to++ = names[3 * number + i];
    }
    *to++ = ' ';
    return to;
}

void clock_to_text(uint64_t ms, char text[CLOCK_TEXT_SIZE]) {
    uint32_t minutes = ms / 60000 % (24 * 60);
    uint64_t days = ms / (24 * 60 * 60000);
    uint32_t week_day = (days + 4) % 7; // 1970 started on a Thursday
    uint32_t year = 1970;
    uint32_t month = 1;

    while (days >= (is_leap_year(year) ? 366 : 365)) {
        days -= is_leap_year(year) ? 366 : 365;
        year++;
    }
    while (month < 12 && clock_from_date(year, month + 1, 1, 0, 0, 0) <= clock_from_date(year, 1, 1, 0, 0, 0) + days * 24 * 60 * 60) {
        month++;
    }
    uint32_t day = days + 1 - (clock_from_date(year, month, 1, 0, 0, 0) - clock_from_date(year, 1, 1, 0, 0, 0)) / (24 * 60 * 60);

    text = add_name(text, "SunMonTueWedThuFriSat", week_day);
    text = add_number(text, day, day < 10 ? 1 : 2);
    *text++ = ' ';
    text = add_name(text, "JanFebMarAprMayJunJulAugSepOctNovDec", month - 1);
    text = add_number(text, year % 10000, 4);
    *text++ = ' ';
    *text++ = ' ';
    text = add_number(text, minutes / 60, 2);
    *text++ = ':';
    text = add_number(text, minutes % 60, 2);
    *text = '\0';
}
