#include "app.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

bool screen_get_size(int* columns, int* rows) {
    int64_t size = system_call(20, 0, 0, 0);

    *columns = size & 0xFFFF;
    *rows = size >> 16 & 0xFFFF;
    return size > 0;
}

bool screen_show_cells(const uint16_t* cells, int columns, int rows, int cursor) {
    int64_t size = columns | rows << 16;

    return system_call(21, (uint64_t) cells, size, cursor) == size;
}

int read_any_key() {
    return system_call(22, 0, 0, 0);
}

bool web_get(const char* address, void* data, uint32_t room, struct WebAnswer* answer) {
    answer->room = room;
    return system_call(23, (uint64_t) address, (uint64_t) data, (uint64_t) answer) == 0;
}
