#include "clipboard.h"

int64_t clipboard_put(int kind, const void* data, size_t size) {
    return system_call(64, kind, (uint64_t) data, size);
}

int64_t clipboard_get(int kind, void* data, size_t room) {
    return system_call(65, kind, (uint64_t) data, room);
}

bool clipboard_is_on_desktop() {
    return (uint64_t) system_call(25, 0, 0, 0) >> 36 & 1;
}
