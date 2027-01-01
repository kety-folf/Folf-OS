#include "file_date.h"
#include "clock.h"

#define FIRST_YEAR 1980
#define LAST_YEAR 2107

uint32_t file_date_from_seconds(uint64_t seconds) {
    struct ClockDate date;

    if (seconds < clock_from_date(FIRST_YEAR, 1, 1, 0, 0, 0)) {
        seconds = clock_from_date(FIRST_YEAR, 1, 1, 0, 0, 0);
    }
    if (seconds > clock_from_date(LAST_YEAR, 12, 31, 23, 59, 59)) {
        seconds = clock_from_date(LAST_YEAR, 12, 31, 23, 59, 59);
    }

    clock_to_date(seconds, &date);
    return ((date.year - FIRST_YEAR) << 9 | date.month << 5 | date.day) << 16 | date.hour << 11 | date.minute << 5 | date.second / 2;
}

uint64_t file_date_to_seconds(uint32_t date) {
    uint32_t year = FIRST_YEAR + (date >> 25);
    uint32_t month = date >> 21 & 15;
    uint32_t day = date >> 16 & 31;
    uint32_t hour = date >> 11 & 31;
    uint32_t minute = date >> 5 & 63;
    uint32_t second = (date & 31) * 2;

    // other systems can leave anything there, and cameras often leave zeros
    if (month < 1 || month > 12 || day < 1) {
        return clock_from_date(FIRST_YEAR, 1, 1, 0, 0, 0);
    }
    if (hour > 23 || minute > 59 || second > 59) {
        hour = minute = second = 0;
    }
    return clock_from_date(year, month, day, hour, minute, second);
}

uint32_t file_date_now() {
    return file_date_from_seconds(clock_ms() / 1000);
}
