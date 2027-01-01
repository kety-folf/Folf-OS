#include "computer.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

bool computer_details(struct ComputerDetails* details) {
    return system_call(55, (uint64_t) details, sizeof(*details), 0) == 0;
}

int computer_programs(struct RunningProgram programs[COMPUTER_MOST_PROGRAMS]) {
    int64_t count = system_call(56, (uint64_t) programs, COMPUTER_MOST_PROGRAMS, sizeof(programs[0]));

    return count > 0 ? count : 0;
}

bool computer_end_program(uint32_t id, bool is_forced) {
    return system_call(57, id, is_forced, 0) == 0;
}
