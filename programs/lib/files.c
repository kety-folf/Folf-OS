#include "files.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

int64_t folder_details(const char* path, uint32_t* next, struct FolderDetails items[FOLDER_AT_ONCE]) {
    return system_call(48, (uint64_t) path, (uint64_t) next, (uint64_t) items);
}

bool drive_details(int number, struct DriveDetails* drive) {
    return system_call(52, number, (uint64_t) drive, 0) == 1;
}

int64_t drive_free(int number) {
    return system_call(59, number, 0, 0);
}

int64_t folder_make(const char* path) {
    return system_call(49, (uint64_t) path, 0, 0);
}

int64_t path_remove(const char* path) {
    return system_call(50, (uint64_t) path, 0, 0);
}

int64_t path_rename(const char* from, const char* to) {
    return system_call(51, (uint64_t) from, (uint64_t) to, 0);
}

bool window_open(const char* program, const char* file) {
    return system_call(53, (uint64_t) program, (uint64_t) file, 0) == 0;
}

bool window_ask_for(int what) {
    return system_call(54, what, 0, 0) == 0;
}

struct Click window_last_click() {
    uint64_t click = system_call(25, 0, 0, 0);

    return (struct Click) {
        .column = click & 0xFFFF,
        .row = click >> 16 & 0xFFFF,
        .is_right = click >> 32 & 1,
        .is_double = click >> 33 & 1,
    };
}

bool key_is_down(int key) {
    return system_call(18, key, 0, 0) == 1;
}

// ---- Text ----

static char* add_digits(char* text, uint32_t number, int digits) {
    for (int i = digits - 1; i >= 0; i--) {
        text[i] = '0' + number % 10;
        number /= 10;
    }
    return text + digits;
}

// The date is in the upper half: 7 bits for the year since 1980, 4 for the month and 5 for
// the day. Below it are 5 bits for the hour, 6 for the minute and 5 for the seconds.
void file_date_text(uint32_t date, char text[DATE_TEXT_SIZE]) {
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    uint32_t month = date >> 21 & 15;
    uint32_t day = date >> 16 & 31;
    uint32_t hour = date >> 11 & 31;
    uint32_t minute = date >> 5 & 63;

    text[0] = '\0';
    if (month < 1 || month > 12 || day < 1 || hour > 23 || minute > 59) {
        return; // other systems can leave anything there
    }
    *text++ = day >= 10 ? '0' + day / 10 : ' ';
    *text++ = '0' + day % 10;
    *text++ = ' ';
    memcpy(text, months + (month - 1) * 3, 3);
    text[3] = ' ';
    text = add_digits(text + 4, 1980 + (date >> 25), 4);
    memcpy(text, "  ", 2);
    text = add_digits(text + 2, hour, 2);
    *text++ = ':';
    text = add_digits(text, minute, 2);
    *text = '\0';
}

const char* problem_name(int64_t problem) {
    switch (problem) {
        case -1: return "it isn't there any more";
        case PROBLEM_EXISTS: return "that name is already used";
        case -3: return "that isn't a folder";
        case -4: return "that is a folder";
        case -5: return "the folder isn't empty";
        case -6: return "it is read-only";
        case -7: return "names can't have / \" * : < > ? \\ | or end with a dot or space";
        case -8: return "the disk is full";
        case -9: return "the file system is damaged";
        case -10: return "the disk reported an error";
        case -11: return "you are not allowed to do that";
        case -51: return "too many files are open";
        case -54: return "the path is wrong or too long";
        case -55: return "a program is using it";
        case -56: return "not enough memory";
        default: return "it didn't work";
    }
}
