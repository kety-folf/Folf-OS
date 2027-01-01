#include "screen.h"

// These numbers are explained in src/impl/kernel/system_calls.c.
#define CALL_SIZES 44
#define CALL_CHOOSE 45

static int64_t choose(struct ScreenSize size, uint64_t how) {
    return system_call(CALL_CHOOSE, size.width | (uint64_t) size.height << 16, how, 0);
}

int screen_get_sizes(struct ScreenSize sizes[SCREEN_MOST_SIZES]) {
    return system_call(CALL_SIZES, (uint64_t) sizes, SCREEN_MOST_SIZES, 0);
}

int64_t screen_try(struct ScreenSize size) {
    return choose(size, 0);
}

int64_t screen_keep(struct ScreenSize size) {
    return choose(size, 1);
}

void screen_go_back() {
    choose((struct ScreenSize) { 0, 0 }, 2);
}
