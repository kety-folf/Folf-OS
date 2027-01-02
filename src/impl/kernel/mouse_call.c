#include "mouse_call.h"
#include "desktop.h"
#include "mouse.h"
#include "open_files.h"

int64_t mouse_call_change(uint64_t speed, uint64_t is_wheel_reversed, uint64_t is_left_handed) {
    if (!desktop_is_running()) {
        return PROBLEM_NO_DESKTOP;
    }
    if (speed < 1 || speed > 5) {
        return PROBLEM_BAD_CALL;
    }
    mouse_set_options(speed, is_wheel_reversed != 0, is_left_handed != 0);
    return 0;
}
