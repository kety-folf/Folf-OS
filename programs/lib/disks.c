#include "disks.h"

// These numbers are explained in src/impl/kernel/system_calls.c.

bool disk_get(int number, struct DiskDetails* details) {
    return system_call(60, number, (uint64_t) details, sizeof(*details)) == 1;
}

int64_t disk_change(const struct DiskChange* change) {
    return system_call(61, (uint64_t) change, sizeof(*change), 0);
}

int64_t disk_check(const struct DiskChange* change, struct DiskReport* report) {
    return system_call(63, (uint64_t) change, (uint64_t) report, sizeof(*report));
}
