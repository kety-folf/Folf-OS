#include "network_call.h"
#include "ip6.h"
#include "net_user.h"
#include "network_cards.h"
#include "network_setup.h"
#include "open_files.h"
#include "permissions.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

static bool may_change() {
    return permissions_is_portable() || permissions_is_admin();
}

static void copy_text(char* to, const char* from, size_t size) {
    size_t length = strlen(from);

    length = length < size - 1 ? length : size - 1;
    memcpy(to, from, length);
    to[length] = '\0';
}

int64_t network_call_get(uint64_t address, uint64_t size) {
    struct NetworkDetails details;
    struct NetworkCard* card = net_card();
    struct Ip6Details ip6;

    size = size < sizeof(details) ? size : sizeof(details);
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memset(&details, 0, sizeof(details));
    if (card != NULL) {
        copy_text(details.card, card->name, sizeof(details.card));
        memcpy(details.number, card->mac, sizeof(card->mac));
        details.has_cable = card->has_link(card);
    }
    details.may_change = may_change();
    details.address = net_settings.address;
    details.mask = net_settings.mask;
    details.gateway = net_settings.gateway;
    net_name_servers(details.name_servers);
    ip6_get_details(&ip6);
    details.ip6_address = ip6.address;
    details.ip6_local = ip6.local;
    details.ip6_router = ip6.router;
    details.ip6_bits = ip6.bits;
    details.is_ip6_taken = ip6.is_taken;
    details.num_cards = network_cards_count();
    details.setup = net_setup;
    memcpy((void*) address, &details, size);
    return 0;
}

// Others may be asking the network for something right now.
static bool take_network() {
    while (!net_take()) {
        if (tasks_current()->is_stop_wanted) {
            return false;
        }
        timer_rest();
    }
    return true;
}

int64_t network_call_change(uint64_t address, uint64_t size) {
    struct NetSetup setup;

    if (size != sizeof(setup)) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy(&setup, (const void*) address, size);
    if (!may_change()) {
        return -(int64_t) FAT_NOT_ALLOWED;
    }
    enum SetupProblem problem = network_setup_check(&setup);
    if (problem != SETUP_FINE) {
        return problem;
    }
    if (!take_network()) {
        return 0; // the program ends now
    }
    enum FatResult result = network_setup_change(&setup);
    net_release();
    return -(int64_t) result;
}

static bool should_stop() {
    return tasks_current()->is_stop_wanted;
}

int64_t network_call_connect() {
    if (!take_network()) {
        return 0;
    }
    net_set_stop(should_stop);
    enum NetResult result = net_connect();
    net_wait_for_ip6();
    net_set_stop(NULL);
    net_release();
    return result == NET_OK ? 0 : PROBLEM_NET - (int64_t) result;
}
