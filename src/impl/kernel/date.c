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

void clock_to_date(uint64_t seconds, struct ClockDate* date) {
    uint64_t days = seconds / (24 * 60 * 60);
    uint32_t rest = seconds % (24 * 60 * 60);
    uint32_t year = 1970;
    uint32_t month = 1;

    *date = (struct ClockDate) { .hour = rest / 3600, .minute = rest / 60 % 60, .second = rest % 60 };
    date->week_day = (days + 4) % 7; // 1970 started on a Thursday
    while (days >= (is_leap_year(year) ? 366 : 365)) {
        days -= is_leap_year(year) ? 366 : 365;
        year++;
    }

    uint64_t year_start = clock_from_date(year, 1, 1, 0, 0, 0);
    while (month < 12 && clock_from_date(year, month + 1, 1, 0, 0, 0) <= year_start + days * 24 * 60 * 60) {
        month++;
    }
    date->year = year;
    date->month = month;
    date->day = days + 1 - (clock_from_date(year, month, 1, 0, 0, 0) - year_start) / (24 * 60 * 60);
}

static void add_date(char* text, const struct ClockDate* date, uint32_t day_digits) {
    text = add_number(text, date->day, day_digits);
    *text++ = ' ';
    text = add_name(text, "JanFebMarAprMayJunJulAugSepOctNovDec", date->month - 1);
    text = add_number(text, date->year % 10000, 4);
    *text++ = ' ';
    *text++ = ' ';
    text = add_number(text, date->hour, 2);
    *text++ = ':';
    text = add_number(text, date->minute, 2);
    *text = '\0';
}

void clock_to_text(uint64_t ms, char text[CLOCK_TEXT_SIZE]) {
    struct ClockDate date;

    clock_to_date(ms / 1000, &date);
    text = add_name(text, "SunMonTueWedThuFriSat", date.week_day);
    add_date(text, &date, date.day < 10 ? 1 : 2);
}

void clock_to_short_text(uint64_t seconds, char text[CLOCK_TEXT_SIZE]) {
    struct ClockDate date;

    clock_to_date(seconds, &date);
    add_date(text, &date, 2);
    if (date.day < 10) {
        text[0] = ' ';
    }
}
