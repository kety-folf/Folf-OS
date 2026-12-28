#include "cpu_state.h"
#include "keyboard.h"
#include "net.h"
#include "open_files.h"
#include "print.h"
#include "program.h"
#include "timer.h"
#include "user_memory.h"

// What programs can ask the kernel to do. These numbers must match
// programs/lib/folf.c, and must never change once programs use them.
enum SystemCall {
    CALL_EXIT = 0,
    CALL_PRINT = 1,
    CALL_READ_KEY = 2,
    CALL_FILE_OPEN = 3,
    CALL_FILE_CREATE = 4,
    CALL_FILE_READ = 5,
    CALL_FILE_WRITE = 6,
    CALL_FILE_CLOSE = 7,
    CALL_FILE_REMOVE = 8,
    CALL_TIME = 9,
    CALL_SLEEP = 10,
    CALL_MEMORY = 11,
    CALL_COLOR = 12,
    CALL_CLEAR = 13,
    CALL_PRINT_PROBLEM = 14,
};

static int64_t call_print(uint64_t address, uint64_t size) {
    if (!user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }

    for (uint64_t i = 0; i < size && !keyboard_is_stop_wanted(); i++) {
        char character = ((const char*) address)[i];

        if (character == '\b') {
            print_backspace();
        } else if (character == '\n' || (character >= ' ' && character < 127)) {
            print_char(character);
        } else if (character == '\t') {
            print_str("    ");
        }
    }

    return size;
}

static int64_t call_sleep(uint64_t time) {
    uint64_t start = timer_ms();

    while (timer_ms() - start < time && !keyboard_is_stop_wanted()) {
        net_poll();
        timer_rest();
    }

    return 0;
}

static int64_t call_with_path(int64_t (*function)(const char*), uint64_t address) {
    char path[PATH_SIZE];

    return user_memory_copy_text(address, path, sizeof(path)) ? function(path) : PROBLEM_BAD_ADDRESS;
}

// Nothing from a program can be trusted. Every address is checked before use.
static int64_t run_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    switch (number) {
        case CALL_EXIT:
            program_exit((int) a);
        case CALL_PRINT:
            return call_print(a, b);
        case CALL_READ_KEY:
            return keyboard_read_char();
        case CALL_FILE_OPEN:
            return call_with_path(open_files_open, a);
        case CALL_FILE_CREATE:
            return call_with_path(open_files_create, a);
        case CALL_FILE_READ:
            return user_memory_check(b, c, true) ? open_files_read(a, (uint8_t*) b, c) : PROBLEM_BAD_ADDRESS;
        case CALL_FILE_WRITE:
            return user_memory_check(b, c, false) ? open_files_write(a, (const uint8_t*) b, c) : PROBLEM_BAD_ADDRESS;
        case CALL_FILE_CLOSE:
            return open_files_close(a);
        case CALL_FILE_REMOVE:
            return call_with_path(open_files_remove, a);
        case CALL_TIME:
            return timer_ms();
        case CALL_SLEEP:
            return call_sleep(a);
        case CALL_MEMORY:
            return program_grow(a);
        case CALL_COLOR:
            print_set_color(a & 15, b & 15);
            return 0;
        case CALL_CLEAR:
            print_clear();
            return 0;
        case CALL_PRINT_PROBLEM:
            print_str(problem_text(a));
            return 0;
        default:
            return PROBLEM_BAD_CALL;
    }
}

// Called by exceptions.asm when a program uses "int 0x80".
void system_call(struct CpuState* state) {
    __asm__ volatile ("sti"); // the keyboard and timer must keep working

    state->rax = run_call(state->rax, state->rdi, state->rsi, state->rdx);
    if (keyboard_is_stop_wanted()) {
        program_stop();
    }
}
