#include "linux_calls.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

// Wait until a file can be read or written. Only the keyboard ever makes a program
// wait; everything else is always ready.

#define READY_READ 0x041 // POLLIN and POLLRDNORM
#define READY_WRITE 0x104 // POLLOUT and POLLWRNORM
#define NOT_OPEN 0x020 // POLLNVAL

struct Question {
    int32_t number; // ignored if it is below 0
    int16_t wanted;
    int16_t ready;
};

struct Time {
    int64_t seconds;
    int64_t billionths;
};

static int16_t get_ready(const struct Question* question) {
    if (question->number < 0) {
        return 0;
    }

    const struct LinuxFile* file = linux_get_file(question->number);
    if (file == NULL) {
        return NOT_OPEN;
    }

    bool can_read = file->kind != LINUX_TERMINAL || linux_terminal_has_keys();
    return question->wanted & ((can_read ? READY_READ : 0) | READY_WRITE);
}

int64_t linux_wait(uint64_t address, uint64_t count, int64_t wait) {
    struct Question* questions = (struct Question*) address;
    uint64_t start = timer_ms();

    if (count > LINUX_FILES) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, count * sizeof(*questions), true)) {
        return LINUX_BAD_ADDRESS;
    }

    while (true) {
        int64_t num_ready = 0;

        for (uint64_t i = 0; i < count; i++) {
            questions[i].ready = get_ready(&questions[i]);
            num_ready += questions[i].ready != 0;
        }
        if (num_ready > 0 || (wait >= 0 && timer_ms() - start >= (uint64_t) wait)) {
            return num_ready;
        }
        if (tasks_current()->is_stop_wanted) {
            return LINUX_INTERRUPTED;
        }
        timer_rest();
    }
}

int64_t linux_wait_time(uint64_t address, uint64_t count, uint64_t time_address) {
    struct Time time;

    if (time_address == 0) {
        return linux_wait(address, count, -1); // as long as it takes
    }
    if (!user_memory_check(time_address, sizeof(time), false)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&time, (const void*) time_address, sizeof(time));
    if (time.seconds < 0 || time.billionths < 0 || time.billionths > 999999999) {
        return LINUX_BAD_VALUE;
    }

    int64_t seconds = time.seconds < UINT32_MAX ? time.seconds : UINT32_MAX;
    return linux_wait(address, count, seconds * 1000 + (time.billionths + 999999) / 1000000);
}
