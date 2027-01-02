#include "linux_calls.h"
#include "string.h"
#include "user_memory.h"

#include <stddef.h>

// A program can't become someone else, but many make sure that they are who they are. Users
// and groups are the same here.

static bool is_own(uint32_t user) {
    return user == UINT32_MAX || user == (uint32_t) linux_get_user();
}

int64_t linux_set_users(uint32_t real, uint32_t used, uint32_t saved) {
    return is_own(real) && is_own(used) && is_own(saved) ? 0 : LINUX_NOT_PERMITTED;
}

int64_t linux_get_users(uint64_t real_address, uint64_t used_address, uint64_t saved_address) {
    const uint64_t addresses[] = { real_address, used_address, saved_address };
    uint32_t user = linux_get_user();

    for (int i = 0; i < 3; i++) {
        if (!user_memory_check(addresses[i], sizeof(user), true)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy((void*) addresses[i], &user, sizeof(user));
    }
    return 0;
}

int64_t linux_get_groups(int room, uint64_t address) {
    uint32_t group = linux_get_user();

    if (room < 0) {
        return LINUX_BAD_VALUE;
    }
    if (room > 0) {
        if (!user_memory_check(address, sizeof(group), true)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy((void*) address, &group, sizeof(group));
    }
    return 1;
}

#define MOST_GROUPS 65536

int64_t linux_set_groups(uint64_t count, uint64_t address) {
    if (count > MOST_GROUPS) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(address, count * sizeof(uint32_t), false)) {
        return LINUX_BAD_ADDRESS;
    }
    for (uint64_t i = 0; i < count; i++) {
        uint32_t group;

        memcpy(&group, (const uint32_t*) address + i, sizeof(group));
        if (group != (uint32_t) linux_get_user()) {
            return LINUX_NOT_PERMITTED;
        }
    }
    return 0;
}
