#include "clock.h"
#include "port.h"
#include "string.h"
#include "timer.h"

#include <stdbool.h>

#define CLOCK_REGISTER 0x70
#define CLOCK_VALUE 0x71

#define REGISTER_STATUS_A 10
#define REGISTER_STATUS_B 11
#define STATUS_A_IS_CHANGING 0x80
#define STATUS_B_IS_24_HOURS 0x02
#define STATUS_B_IS_BINARY 0x04
#define HOUR_IS_PM 0x80

#define NUM_VALUES 6

static uint64_t start_ms = 0; // the time when timer_ms() was 0

static uint8_t read_register(uint8_t number) {
    port_write(CLOCK_REGISTER, number);
    return port_read(CLOCK_VALUE);
}

// Second, minute, hour, day, month and year
static void read_values(uint8_t values[NUM_VALUES]) {
    static const uint8_t registers[NUM_VALUES] = { 0, 2, 4, 7, 8, 9 };
    uint64_t start = timer_ms();

    // don't wait forever if there is no such clock
    while ((read_register(REGISTER_STATUS_A) & STATUS_A_IS_CHANGING) && timer_ms() - start < 10) {
    }
    for (int i = 0; i < NUM_VALUES; i++) {
        values[i] = read_register(registers[i]);
    }
}

void clock_init() {
    uint8_t values[NUM_VALUES];
    uint8_t again[NUM_VALUES];

    // it may change while we read it, so read until it is the same twice
    read_values(values);
    for (int i = 0; i < 5; i++) {
        read_values(again);
        if (memcmp(values, again, NUM_VALUES) == 0) {
            break;
        }
        memcpy(values, again, NUM_VALUES);
    }

    uint8_t status = read_register(REGISTER_STATUS_B);
    bool is_pm = !(status & STATUS_B_IS_24_HOURS) && (values[2] & HOUR_IS_PM);
    if (!(status & STATUS_B_IS_24_HOURS)) {
        values[2] &= ~HOUR_IS_PM;
    }
    if (!(status & STATUS_B_IS_BINARY)) {
        for (int i = 0; i < NUM_VALUES; i++) {
            values[i] = (values[i] >> 4) * 10 + (values[i] & 15);
        }
    }
    if (!(status & STATUS_B_IS_24_HOURS)) {
        values[2] = values[2] % 12 + (is_pm ? 12 : 0);
    }

    if (values[3] >= 1 && values[3] <= 31 && values[4] >= 1 && values[4] <= 12 && values[5] <= 99) {
        start_ms = clock_from_date(2000 + values[5], values[4], values[3], values[2], values[1], values[0]) * 1000 - timer_ms();
    }
}

uint64_t clock_ms() {
    return start_ms + timer_ms();
}
