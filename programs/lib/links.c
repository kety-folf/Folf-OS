#include "links.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

int64_t path_details(const char* path, struct PathDetails* details) {
    return system_call(75, (uint64_t) path, (uint64_t) details, 0);
}

int64_t link_make(const char* target, const char* path) {
    return system_call(76, (uint64_t) target, (uint64_t) path, 0);
}

int64_t path_add_name(const char* file, const char* path) {
    return system_call(76, (uint64_t) file, (uint64_t) path, 1);
}

int64_t path_set_mode(const char* path, uint32_t mode) {
    return system_call(77, (uint64_t) path, 0, mode);
}

int64_t path_set_user(const char* path, uint32_t user) {
    return system_call(77, (uint64_t) path, 1, user);
}

int64_t path_set_group(const char* path, uint32_t group) {
    return system_call(77, (uint64_t) path, 2, group);
}
