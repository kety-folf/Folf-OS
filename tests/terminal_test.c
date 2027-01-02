// Tests for terminals that programs make. Runs on the build machine: make test
//
// Linux has them too, so the same things are typed and printed in one of each, and both
// must always give the same.
#include "console.h"
#include "memory.h"
#include "streams.h"
#include "tasks.h"
#include "terminals.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- The rest of the kernel ----

static struct Task tasks[MAX_TASKS];
static struct LinuxProgram program;
static int last_signal;
static uint64_t now;

void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* memory) { free(memory); }
struct Task* tasks_current() { return &tasks[1]; }
struct Task* tasks_get(int number) { return &tasks[number]; }
bool tasks_is_interrupted() { return last_signal != 0; }
void tasks_interrupt(struct Task* task, int signal) { (void) task; last_signal = signal; }
uint64_t timer_ms() { return now; }
void timer_rest() { now++; CHECK(now < 1000000); }
void linux_terminal_init(struct LinuxTerminal* terminal) { memset(terminal, 0, sizeof(*terminal)); }

// ---- The tests ----

static int keeper, normal; // those of Linux
static struct Terminal* terminal;

static void open_both() {
    int lock = 0;

    keeper = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_NONBLOCK);
    CHECK(keeper >= 0 && ioctl(keeper, TIOCSPTLCK, &lock) == 0);
    normal = ioctl(keeper, TIOCGPTPEER, O_RDWR | O_NOCTTY | O_NONBLOCK);
    CHECK(normal >= 0);
    terminal = terminal_make();
    CHECK(terminal != NULL && !terminal_open(terminal, TERMINAL_NORMAL));
    terminal_set_locked(terminal, false);
    CHECK(terminal_open(terminal, TERMINAL_NORMAL) && terminal_find(terminal_number(terminal)) == terminal);
}

static void close_both() {
    close(keeper);
    close(normal);
    terminal_close(terminal, TERMINAL_KEEPER);
    terminal_close(terminal, TERMINAL_NORMAL);
}

static void set(tcflag_t input, tcflag_t output, tcflag_t local, int minimum) {
    struct termios settings;

    CHECK(tcgetattr(normal, &settings) == 0);
    settings.c_iflag = input;
    settings.c_oflag = output;
    settings.c_lflag = local;
    settings.c_cc[VMIN] = minimum;
    settings.c_cc[VTIME] = 0;
    CHECK(tcsetattr(normal, TCSANOW, &settings) == 0);

    struct LinuxTerminal* ours = terminal_settings(terminal);
    ours->input_flags = input;
    ours->output_flags = output;
    ours->local_flags = local;
    memcpy(ours->characters, settings.c_cc, sizeof(ours->characters));
    terminal_settings_changed(terminal);
}

static int64_t linux_result(ssize_t result) {
    return result >= 0 ? result : errno == EAGAIN ? STREAM_MUST_WAIT : errno == EIO ? TERMINAL_NOT_YOURS : -1;
}

static void check_read(enum TerminalEnd end, uint64_t size) {
    static uint8_t ours[20000], theirs[20000];
    // what is typed reaches the other end a moment later
    struct pollfd wait = { .fd = end == TERMINAL_KEEPER ? keeper : normal, .events = POLLIN };
    bool is_ready = terminal_can_read(terminal, end);

    for (int i = 0, count = -1; i < 15 && count != (int) terminal_waiting(terminal, end); i++) {
        CHECK(ioctl(wait.fd, FIONREAD, &count) == 0);
        if (i > 0) usleep(50);
    }
    int found = poll(&wait, 1, is_ready ? 1000 : 0);
    CHECK((found > 0 && (wait.revents & (POLLIN | POLLHUP))) == is_ready);
    int64_t result = terminal_read(terminal, end, ours, size, false);
    int64_t right = linux_result(read(wait.fd, theirs, size));
    // on a busy computer the rest can come later still, but what is already there isn't late
    struct pollfd more = { .fd = wait.fd, .events = POLLIN };
    if (right > 0 && right < result && poll(&more, 1, 0) == 0) {
        for (int i = 0; i < 200 && right < result; i++) {
            usleep(1000);
            int64_t rest = read(wait.fd, theirs + right, result - right);
            right += rest > 0 ? rest : 0;
        }
    }
    if (result != right || (result > 0 && memcmp(ours, theirs, result) != 0)) {
        printf("FAILED: read of %lu at end %d: ours %ld, Linux %ld\n", size, end, result, right);
        for (int64_t i = 0; i < result; i++) printf("%02x ", ours[i]);
        printf("\n");
        for (int64_t i = 0; i < right; i++) printf("%02x ", theirs[i]);
        printf("\n");
        exit(1);
    }
}

static void write_both(enum TerminalEnd end, const void* data, uint64_t size) {
    int64_t result = terminal_write(terminal, end, data, size, false);
    int64_t right = linux_result(write(end == TERMINAL_KEEPER ? keeper : normal, data, size));
    if (result != right) {
        printf("FAILED: write of %lu at end %d: ours %ld, Linux %ld\n", size, end, result, right);
        exit(1);
    }
    if (end == TERMINAL_KEEPER) {
        tcdrain(normal);
    }
}

static void test_random() {
    static const char typed[] = "abc DE_.7\n\r\t\x03\x04\x7F\x17\x15\x16\x1A\x1C\x01\x1B";
    static const tcflag_t locals[] = { ISIG, ICANON, ECHO, ECHOE, ECHOK | ECHOKE, ECHONL, NOFLSH, ECHOCTL, IEXTEN };
    static const tcflag_t inputs[] = { INLCR, IGNCR, ICRNL, IXON };
    static const tcflag_t outputs[] = { OPOST, ONLCR, OCRNL };

    for (int round = 0; round < 100; round++) {
        srand(round);
        open_both();
        for (int i = 0; i < 40; i++) {
            uint8_t text[40];
            int length = 1 + rand() % sizeof(text);
            bool is_typed = rand() % 2;

            for (int j = 0; j < length; j++) text[j] = typed[rand() % (sizeof(typed) - 1)];
            if (i == 0 || rand() % 12 == 0) {
                // without what is typed halfway, because Linux does that in its own way
                check_read(TERMINAL_KEEPER, 20000);
                CHECK(tcflush(normal, TCIFLUSH) == 0);
                terminal_forget(terminal, TERMINAL_NORMAL, true, false);
                tcflag_t input = 0, output = 0, local = 0;
                for (size_t j = 0; j < sizeof(inputs) / sizeof(*inputs); j++) input |= rand() % 2 ? inputs[j] : 0;
                for (size_t j = 0; j < sizeof(outputs) / sizeof(*outputs); j++) output |= rand() % 2 ? outputs[j] : 0;
                for (size_t j = 0; j < sizeof(locals) / sizeof(*locals); j++) local |= rand() % 3 ? locals[j] : 0;
                if (round % 4 == 0) { input = ICRNL | IXON; output = OPOST | ONLCR; local = ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHOKE | ECHOCTL | IEXTEN; }
                set(input, output, local, 1);
            }
            for (int j = 0; j < length && is_typed; j++) {
                write_both(TERMINAL_KEEPER, &text[j], 1);
                check_read(TERMINAL_KEEPER, 20000); // or a signal could be faster than what is shown
                if (text[j] == 3 || text[j] == 0x1A || text[j] == 0x1C) usleep(300); // Linux forgets a moment later
            }
            if (!is_typed && terminal_can_write(terminal, TERMINAL_NORMAL)) {
                write_both(TERMINAL_NORMAL, text, length);
            }
            check_read(TERMINAL_KEEPER, 20000);
            check_read(TERMINAL_NORMAL, 1 + rand() % 50);
        }
        close_both();
    }
}

static void test_rest() {
    uint8_t data[100];

    open_both(); // letters of several bytes
    set(ICRNL | IUTF8, OPOST | ONLCR, ICANON | ECHO | ECHOE, 1);
    write_both(TERMINAL_KEEPER, "a\xC3\xA4\x7F" "b\xE2\x82\xAC\x7F\n", 10);
    check_read(TERMINAL_KEEPER, 100);
    check_read(TERMINAL_NORMAL, 100);

    // everyone at the normal end is gone
    close(normal);
    terminal_close(terminal, TERMINAL_NORMAL);
    CHECK(terminal_is_cut(terminal, TERMINAL_KEEPER));
    CHECK(terminal_read(terminal, TERMINAL_KEEPER, data, 9, true) == TERMINAL_NOT_YOURS && read(keeper, data, 9) == -1 && errno == EIO);
    close(keeper);
    terminal_close(terminal, TERMINAL_KEEPER);

    // signals, and programs in the background
    terminal = terminal_make();
    terminal_set_locked(terminal, false);
    CHECK(terminal_open(terminal, TERMINAL_NORMAL));
    tasks[1] = (struct Task) { .state = TASK_RUNNING, .group = 1, .linux_program = &program };
    program.terminal = terminal;
    program.session = 1;
    terminal_join(terminal);
    terminal_set_session(terminal, 1, 1);
    terminal_settings(terminal)->local_flags = 013;
    terminal_settings(terminal)->characters[0] = 3;
    CHECK(terminal_write(terminal, TERMINAL_KEEPER, (const uint8_t*) "ab\3", 3, true) == 3 && last_signal == 2);
    CHECK(terminal_read(terminal, TERMINAL_NORMAL, data, 9, false) == STREAM_MUST_WAIT);
    last_signal = 0;
    uint16_t size[4] = { 50, 90 };
    terminal_set_size(terminal, size);
    CHECK(last_signal == 28 && terminal_size(terminal)[1] == 90);
    last_signal = 0;
    terminal_set_group(terminal, 2);
    CHECK(terminal_read(terminal, TERMINAL_NORMAL, data, 9, true) == STREAM_INTERRUPTED && last_signal == 21);
    tasks[1].signals_ignored = SIGNAL_BIT(21);
    CHECK(terminal_read(terminal, TERMINAL_NORMAL, data, 9, true) == TERMINAL_NOT_YOURS);
    last_signal = 0;
    terminal_set_group(terminal, 1);

    // a program that only waits for some time
    terminal_settings(terminal)->local_flags = 0;
    terminal_settings(terminal)->characters[5] = 3;
    now = 0;
    CHECK(terminal_read(terminal, TERMINAL_NORMAL, data, 9, true) == 0 && now == 300);

    terminal_close(terminal, TERMINAL_KEEPER);
    CHECK(last_signal == SIGNAL_CONTINUE);
    last_signal = 0;
    CHECK(terminal_read(terminal, TERMINAL_NORMAL, data, 9, true) == 0);
    CHECK(terminal_write(terminal, TERMINAL_NORMAL, data, 9, true) == TERMINAL_NOT_YOURS);
    int number = terminal_number(terminal);
    terminal_close(terminal, TERMINAL_NORMAL);
    CHECK(terminal_find(number) != NULL);
    terminal_leave(terminal);
    CHECK(terminal_find(number) == NULL);
}

int main() {
    test_random();
    test_rest();
    printf("All terminal tests passed.\n");
}
