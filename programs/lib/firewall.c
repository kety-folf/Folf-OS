#include "firewall.h"
#include "files.h"

// These numbers are explained in src/impl/kernel/system_calls.c.
#define CALL_DETAILS 83
#define CALL_CHANGE 84

bool firewall_details(struct FirewallDetails* details) {
    memset(details, 0, sizeof(*details));
    return system_call(CALL_DETAILS, (uint64_t) details, sizeof(*details), 0) == 0;
}

const char* firewall_change(const struct Firewall* firewall) {
    int64_t result = system_call(CALL_CHANGE, (uint64_t) firewall, sizeof(*firewall), 0);

    return result == 0 ? NULL : problem_name(result);
}
