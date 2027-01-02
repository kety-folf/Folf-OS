#include "firewall.h"
#include "net.h"
#include "string.h"
#include "timer.h"

#define NUM_EXPECTED 256
#define EXPECTED_TIME (3 * 60 * 1000)

static struct Firewall firewall = { .answers_ping = true };

// Who may answer
static struct {
    struct NetAddress address;
    uint16_t their_port;
    uint16_t our_port; // 0 if this place is free
    uint64_t until;
} expected[NUM_EXPECTED];

static struct {
    struct FirewallBlocked blocked;
    uint64_t last;
} blocked_list[FIREWALL_MOST_BLOCKED];

const struct Firewall* firewall_now() {
    return &firewall;
}

void firewall_use(const struct Firewall* new) {
    firewall = *new;
}

bool firewall_is_good(const struct Firewall* new) {
    if (new->num_rules > FIREWALL_MOST_RULES) {
        return false;
    }
    for (uint32_t i = 0; i < new->num_rules; i++) {
        if (!firewall_is_good_rule(&new->rules[i])) {
            return false;
        }
    }
    return true;
}

// ---- Rules ----

static bool has_rule(enum FirewallKind kind, uint8_t protocol, struct NetAddress address, uint16_t port) {
    for (uint32_t i = 0; i < firewall.num_rules; i++) {
        const struct FirewallRule* rule = &firewall.rules[i];

        if (rule->kind == kind && (rule->protocols & protocol) && port >= rule->first_port && port <= rule->last_port
            && net_is_in_network(address, rule->address, rule->bits)) {
            return true;
        }
    }
    return false;
}

// A question for everyone is answered by someone with another address.
static bool is_for_many(struct NetAddress address) {
    uint32_t number = net_v4_number(address);

    return net_is_multicast(address) || number >> 28 == 0xE || (number & 0xFF) == 0xFF;
}

static bool is_expected(struct NetAddress from, uint16_t from_port, uint16_t our_port) {
    for (int i = 0; i < NUM_EXPECTED; i++) {
        if (expected[i].our_port == our_port && expected[i].their_port == from_port && timer_ms() < expected[i].until
            && (net_is_same(expected[i].address, from) || (is_for_many(expected[i].address) && net_kind(expected[i].address) == net_kind(from)))) {
            return true;
        }
    }
    return false;
}

bool firewall_lets_in(uint8_t protocol, struct NetAddress from, uint16_t from_port, uint16_t our_port) {
    return !firewall.is_on || net_is_here(from) || has_rule(FIREWALL_ALLOW, protocol, from, our_port)
        || (protocol == FIREWALL_UDP && our_port != 0 && is_expected(from, from_port, our_port));
}

bool firewall_lets_out(uint8_t protocol, struct NetAddress to, uint16_t port) {
    return !firewall.is_on || net_is_here(to) || !has_rule(FIREWALL_BLOCK, protocol, to, port);
}

bool firewall_answers_ping() {
    return !firewall.is_on || firewall.answers_ping;
}

// This is also remembered while the firewall is off, so that switching it on breaks nothing.
void firewall_expect_answer(struct NetAddress from, uint16_t from_port, uint16_t our_port) {
    int place = 0;

    for (int i = 0; i < NUM_EXPECTED; i++) {
        if (expected[i].our_port == our_port && expected[i].their_port == from_port && net_is_same(expected[i].address, from)) {
            place = i;
            break;
        }
        if (expected[i].until < expected[place].until) {
            place = i; // the oldest one
        }
    }
    expected[place].address = from;
    expected[place].their_port = from_port;
    expected[place].our_port = our_port;
    expected[place].until = timer_ms() + EXPECTED_TIME;
}

// ---- What was blocked ----

void firewall_was_blocked(bool is_outgoing, uint8_t protocol, struct NetAddress address, uint16_t port) {
    int place = 0;

    for (int i = 0; i < FIREWALL_MOST_BLOCKED; i++) {
        struct FirewallBlocked* blocked = &blocked_list[i].blocked;

        if (blocked->count > 0 && blocked->is_outgoing == is_outgoing && blocked->protocol == protocol && blocked->port == port
            && net_is_same(blocked->address, address)) {
            blocked->count += blocked->count < UINT32_MAX;
            blocked_list[i].last = timer_ms();
            return;
        }
        if (blocked_list[place].blocked.count > 0 && (blocked->count == 0 || blocked_list[i].last < blocked_list[place].last)) {
            place = i;
        }
    }
    blocked_list[place].blocked = (struct FirewallBlocked) { .address = address, .port = port, .protocol = protocol, .is_outgoing = is_outgoing, .count = 1 };
    blocked_list[place].last = timer_ms();
}

int firewall_get_blocked(struct FirewallBlocked blocked[FIREWALL_MOST_BLOCKED]) {
    bool is_done[FIREWALL_MOST_BLOCKED] = { false };
    int count = 0;

    while (true) {
        int newest = -1;

        for (int i = 0; i < FIREWALL_MOST_BLOCKED; i++) {
            if (!is_done[i] && blocked_list[i].blocked.count > 0 && (newest < 0 || blocked_list[i].last > blocked_list[newest].last)) {
                newest = i;
            }
        }
        if (newest < 0) {
            return count;
        }
        is_done[newest] = true;
        blocked[count] = blocked_list[newest].blocked;
        blocked[count++].seconds = (timer_ms() - blocked_list[newest].last) / 1000;
    }
}
