#include "pixels.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

int pixels_open(struct PixelWindow* window) {
    return system_call(78, (uint64_t) window, 0, 0);
}

int pixels_change(int number, struct PixelWindow* window, uint32_t what) {
    return system_call(79, number, (uint64_t) window, what);
}

int pixels_close(int number) {
    return system_call(79, number, 0, 0);
}

int pixels_show(int number, const struct PixelPart* part) {
    return system_call(80, number, (uint64_t) part, 0);
}

bool pixels_next_event(struct PixelEvent* event) {
    return system_call(81, (uint64_t) event, 0, 0) == 1;
}

int64_t file_write_now(int file, const void* data, size_t size) {
    return system_call(82, file, (uint64_t) data, size);
}
