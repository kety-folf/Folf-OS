#include "swap.h"
#include "files.h"

// These numbers are explained in src/impl/kernel/system_calls.c.
#define CALL_DETAILS 85
#define CALL_CHANGE 86

const char* swap_problem(int problem); // also in src/impl/kernel/swap_text.c

bool swap_details(struct SwapDetails* details, bool is_all) {
    memset(details, 0, sizeof(*details));
    return system_call(CALL_DETAILS, (uint64_t) details, sizeof(*details), is_all) == 0;
}

const char* swap_change(uint64_t size) {
    int64_t result = system_call(CALL_CHANGE, size, 0, 0);

    return result == 0 ? NULL : result < 0 ? problem_name(result) : swap_problem(result);
}
