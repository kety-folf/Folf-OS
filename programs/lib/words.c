#include "words.h"

void add_text(char* text, size_t size, const char* more) {
    size_t length = strlen(text);

    while (*more != '\0' && length + 1 < size) {
        text[length++] = *more++;
    }
    text[length] = '\0';
}

static void add_digits(char* text, size_t size, uint64_t number, bool has_commas) {
    char digits[32];
    int place = sizeof(digits) - 1;
    int count = 0;

    digits[place] = '\0';
    do {
        if (has_commas && count > 0 && count % 3 == 0) {
            digits[--place] = ',';
        }
        digits[--place] = '0' + number % 10;
        number /= 10;
        count++;
    } while (number > 0);
    add_text(text, size, digits + place);
}

void add_number(char* text, size_t size, uint64_t number) {
    add_digits(text, size, number, false);
}

void add_long_number(char* text, size_t size, uint64_t number) {
    add_digits(text, size, number, true);
}

void add_size(char* text, size_t size, uint64_t bytes) {
    static const char* const units[] = { " KB", " MB", " GB", " TB" };
    uint64_t rest = bytes;
    int unit = -1;

    if (bytes < 1024) {
        add_number(text, size, bytes);
        add_text(text, size, bytes == 1 ? " byte" : " bytes");
        return;
    }
    while (rest >= 1024 * 1024 && unit < 2) {
        rest /= 1024;
        unit++;
    }
    unit++;
    uint64_t tenths = rest * 10 / 1024;
    add_number(text, size, tenths / 10);
    if (tenths < 100) {
        add_text(text, size, ".");
        add_number(text, size, tenths % 10);
    }
    add_text(text, size, units[unit]);
}

static void add_two_digits(char* text, size_t size, uint64_t number) {
    add_text(text, size, number < 10 ? ":0" : ":");
    add_number(text, size, number);
}

void add_time(char* text, size_t size, uint64_t ms) {
    uint64_t seconds = ms / 1000;
    uint64_t days = seconds / 86400;
    uint64_t hours = seconds / 3600 % 24;

    if (days > 0) {
        add_number(text, size, days);
        add_text(text, size, days == 1 ? " day " : " days ");
    }
    if (days > 0 || hours > 0) {
        add_number(text, size, hours);
        add_two_digits(text, size, seconds / 60 % 60);
    } else {
        add_number(text, size, seconds / 60);
    }
    add_two_digits(text, size, seconds % 60);
}
