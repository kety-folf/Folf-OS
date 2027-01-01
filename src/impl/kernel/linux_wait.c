#include "linux_calls.h"
#include "net.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

// Wait until a file can be read or written. Only the keyboard, pipes and sockets ever make
// a program wait; everything else is always ready.

#define READY_READ 0x041 // POLLIN and POLLRDNORM
#define READY_WRITE 0x104 // POLLOUT and POLLWRNORM
#define NO_READER 0x008 // POLLERR
#define NO_WRITER 0x010 // POLLHUP
#define NOT_OPEN 0x020 // POLLNVAL
#define HAS_ENDED 0x2000 // POLLRDHUP: the other side won't write more

#define MAX_BITS 1024 // that fit in a set of numbers

// What to do with a number (FUTEX_ on Linux). The rest of the command are settings.
#define NUMBER_COMMAND 0x7F
#define NUMBER_REAL_CLOCK 0x100
#define NUMBER_WAIT 0
#define NUMBER_WAKE 1
#define NUMBER_WAIT_UNTIL 9 // until a time of the clock
#define NUMBER_WAKE_SOME 10

struct Question {
    int32_t number; // ignored if it is below 0
    int16_t wanted;
    int16_t ready;
};

struct Time {
    int64_t seconds;
    int64_t billionths;
};

static int16_t get_socket_ready(const struct Socket* socket) {
    struct SocketState state;

    socket_get_state(socket, &state);
    return (state.can_read ? READY_READ : 0) | (state.can_write ? READY_WRITE : 0) | (state.is_ended ? HAS_ENDED : 0)
        | (state.is_cut ? NO_WRITER : 0) | (state.has_problem ? NO_READER : 0);
}

bool linux_can_wait(const struct LinuxFile* file) {
    return file->kind == LINUX_TERMINAL || file->kind == LINUX_PIPE || file->kind == LINUX_SOCKET || file->kind == LINUX_WATCH;
}

int16_t linux_get_ready(const struct LinuxFile* file, int16_t wanted) {
    if (file->kind == LINUX_WATCH) {
        return wanted & (linux_watch_is_ready(file->watch) ? READY_READ : 0);
    }
    if (file->kind == LINUX_SOCKET) {
        return get_socket_ready(file->stream->socket) & (wanted | NO_WRITER | NO_READER);
    }
    if (file->kind == LINUX_PIPE) {
        bool is_reader = linux_can_read(file);
        int16_t ready = is_reader ? (stream_waiting(file->stream) > 0 ? READY_READ : 0) : stream_can_write(file->stream) ? READY_WRITE : 0;

        return (wanted & ready) | (!stream_is_cut(file->stream) ? 0 : is_reader ? NO_WRITER : NO_READER);
    }

    bool can_read = file->kind != LINUX_TERMINAL || linux_terminal_has_keys();
    return wanted & ((can_read ? READY_READ : 0) | READY_WRITE);
}

static int16_t get_ready(const struct Question* question) {
    if (question->number < 0) {
        return 0;
    }

    const struct LinuxFile* file = linux_get_file(question->number);
    return file != NULL ? linux_get_ready(file, question->wanted) : NOT_OPEN;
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

        net_poll();
        for (uint64_t i = 0; i < count; i++) {
            questions[i].ready = get_ready(&questions[i]);
            num_ready += questions[i].ready != 0;
        }
        if (num_ready > 0 || (wait >= 0 && timer_ms() - start >= (uint64_t) wait)) {
            return num_ready;
        }
        if (tasks_is_interrupted()) {
            return LINUX_INTERRUPTED;
        }
        timer_rest();
    }
}

int64_t linux_wait_number(uint64_t address, int command, uint32_t value, uint64_t time_address) {
    int kind = command & NUMBER_COMMAND;

    if (address % sizeof(uint32_t) != 0) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, sizeof(uint32_t), false)) {
        return LINUX_BAD_ADDRESS;
    }
    if (kind == NUMBER_WAKE || kind == NUMBER_WAKE_SOME) {
        return 0; // nobody is waiting
    }
    if (kind != NUMBER_WAIT && kind != NUMBER_WAIT_UNTIL) {
        return LINUX_UNKNOWN_CALL;
    }
    if (*(const uint32_t*) address != value) {
        return LINUX_TRY_AGAIN;
    }

    if (time_address != 0) {
        bool is_real = command & NUMBER_REAL_CLOCK;
        int64_t result = linux_sleep(is_real ? 0 : 1, kind == NUMBER_WAIT_UNTIL, time_address, 0);
        return result == 0 ? LINUX_TIME_IS_UP : result;
    }
    while (!tasks_is_interrupted()) {
        timer_rest();
    }
    return LINUX_INTERRUPTED;
}

// Which numbers are ready. Returns how many, or what is wrong.
static int64_t check_sets(int count, uint64_t sets[3][MAX_BITS / 64], uint64_t ready[3][MAX_BITS / 64]) {
    // what can be read, written, or is urgent, which nothing ever is
    static const int16_t wanted[3] = { READY_READ | NO_WRITER | NO_READER, READY_WRITE | NO_READER, 0 };
    int64_t total = 0;

    memset(ready, 0, 3 * sizeof(ready[0]));
    for (int i = 0; i < count; i++) {
        uint64_t bit = 1ull << (i % 64);

        if (!((sets[0][i / 64] | sets[1][i / 64] | sets[2][i / 64]) & bit)) {
            continue;
        }
        struct Question question = { .number = i, .wanted = READY_READ | READY_WRITE };
        int16_t found = get_ready(&question);
        if (found & NOT_OPEN) {
            return LINUX_BAD_FILE;
        }
        for (int j = 0; j < 3; j++) {
            if ((sets[j][i / 64] & bit) && (found & wanted[j])) {
                ready[j][i / 64] |= bit;
                total++;
            }
        }
    }
    return total;
}

int64_t linux_select(int count, const uint64_t addresses[3], uint64_t time_address, bool is_old) {
    uint64_t sets[3][MAX_BITS / 64] = { 0 };
    uint64_t ready[3][MAX_BITS / 64];
    struct Time time;
    uint64_t start = timer_ms();
    uint64_t wait = UINT64_MAX;
    int64_t result;

    if (count < 0) {
        return LINUX_BAD_VALUE;
    }
    count = count < MAX_BITS ? count : MAX_BITS;
    uint64_t size = (count + 63) / 64 * sizeof(uint64_t);
    for (int i = 0; i < 3; i++) {
        if (addresses[i] != 0 && !user_memory_check(addresses[i], size, true)) {
            return LINUX_BAD_ADDRESS;
        }
        if (addresses[i] != 0) {
            memcpy(sets[i], (const void*) addresses[i], size);
        }
    }
    if (time_address != 0) {
        int64_t parts = is_old ? 1000 : 1000000; // in a ms

        if (!user_memory_check(time_address, sizeof(time), is_old)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(&time, (const void*) time_address, sizeof(time));
        if (time.seconds < 0 || time.billionths < 0 || (!is_old && time.billionths > 999999999)) {
            return LINUX_BAD_VALUE;
        }
        wait = (time.seconds < UINT32_MAX ? (uint64_t) time.seconds : UINT32_MAX) * 1000 + time.billionths / parts + (time.billionths % parts != 0);
    }

    while (true) {
        net_poll();
        result = check_sets(count, sets, ready);
        if (result != 0 || timer_ms() - start >= wait) {
            break;
        }
        if (tasks_is_interrupted()) {
            result = LINUX_INTERRUPTED;
            break;
        }
        timer_rest();
    }

    if (is_old && time_address != 0) {
        uint64_t used = timer_ms() - start;
        uint64_t left = used < wait ? wait - used : 0;

        time = (struct Time) { left / 1000, left % 1000 * 1000 };
        memcpy((void*) time_address, &time, sizeof(time));
    }
    for (int i = 0; i < 3 && result >= 0; i++) {
        if (addresses[i] != 0) {
            memcpy((void*) addresses[i], ready[i], size);
        }
    }
    return result;
}

int64_t linux_read_wait(uint64_t time_address, int64_t* wait) {
    struct Time time;

    if (time_address == 0) {
        *wait = -1; // as long as it takes
        return 0;
    }
    if (!user_memory_check(time_address, sizeof(time), false)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&time, (const void*) time_address, sizeof(time));
    if (time.seconds < 0 || time.billionths < 0 || time.billionths > 999999999) {
        return LINUX_BAD_VALUE;
    }

    int64_t seconds = time.seconds < UINT32_MAX ? time.seconds : UINT32_MAX;
    *wait = seconds * 1000 + (time.billionths + 999999) / 1000000;
    return 0;
}

int64_t linux_wait_time(uint64_t address, uint64_t count, uint64_t time_address) {
    int64_t wait;
    int64_t problem = linux_read_wait(time_address, &wait);

    return problem != 0 ? problem : linux_wait(address, count, wait);
}
