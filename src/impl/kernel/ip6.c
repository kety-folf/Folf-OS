#include "ip6.h"
#include "bytes.h"
#include "connections.h"
#include "firewall.h"
#include "net_frames.h"
#include "sha256.h"
#include "string.h"
#include "timer.h"
#include "udp.h"

#include <stddef.h>

#define IP6_SIZE 40
#define LEAST_MTU 1280 // every network can send packets of this size
#define MOST_MTU (FRAME_SIZE - ETHERNET_SIZE)
#define USUAL_HOPS 64
#define OWN_NETWORK_HOPS 255 // a router would have made it smaller, so it can't come from outside

// What comes after the header
#define PART_HOPS 0
#define PART_ROUTING 43
#define PART_PIECE 44
#define PART_OPTIONS 60
#define PROTOCOL_ICMP6 58

#define ICMP_SIZE 8
#define ICMP_UNREACHABLE 1
#define ICMP_TIME_EXCEEDED 3
#define ICMP_BAD_HEADER 4
#define ICMP_ECHO_REQUEST 128
#define ICMP_ECHO_REPLY 129
#define ICMP_GROUP_QUERY 130
#define ICMP_ROUTER_QUESTION 133
#define ICMP_ROUTER_ANSWER 134
#define ICMP_NEIGHBOUR_QUESTION 135
#define ICMP_NEIGHBOUR_ANSWER 136
#define ICMP_GROUP_REPORT 143

#define ANSWER_IS_ASKED 0x40
#define ANSWER_REPLACES 0x20

#define OPTION_SENDER_MAC 1
#define OPTION_TARGET_MAC 2
#define OPTION_NETWORK 3
#define OPTION_MTU 5
#define OPTION_NAME_SERVERS 25
#define NETWORK_IS_OURS 0x80 // computers in it can be reached without the router
#define NETWORK_MAKE_ADDRESS 0x40

#define GROUP_IS 2 // we are in this group
#define GROUP_JOIN 4

#define MOST_OWN 6 // addresses. The first one is always the one for our own network.
#define MOST_NETWORKS 6
#define MOST_ROUTERS 2
#define MOST_SERVERS 2
#define MAKE_TRIES 3

// Times in ms
#define CHECK_TIME 1000 // for another computer to say that it has our address
#define ASK_AGAIN 1100
#define ASK_LATER 4000
#define MOST_ASKS 3
#define FIRST_ANSWER_TIME 1500
#define LONG_PAUSE 60000
#define LEAST_LIFE (2 * 60 * 60 * 1000) // so that a fake packet can't end an address at once
#define FOREVER UINT64_MAX

enum OwnState {
    OWN_NONE,
    OWN_CHECKING, // is it free?
    OWN_READY,
    OWN_TAKEN,
};

static struct {
    struct NetAddress address;
    enum OwnState state;
    uint32_t bits;
    bool is_chosen; // by someone, and not made here
    int tries;
    uint64_t ready_at;
    uint64_t best_until; // then others are better for something new
    uint64_t until;
} own[MOST_OWN];

struct Known {
    struct NetAddress address;
    uint32_t bits; // only for networks
    uint64_t until;
};
static struct Known networks[MOST_NETWORKS]; // that are our own
static struct Known routers[MOST_ROUTERS];
static struct Known servers[MOST_SERVERS];

static bool is_on = false;
static bool has_heard; // from a router
static uint64_t started_at;
static uint64_t last_work;
static int asks; // for a router
static uint64_t next_ask;
static uint32_t mtu = MOST_MTU;
static uint8_t hops = USUAL_HOPS;

static uint8_t* const header = net_frame + ETHERNET_SIZE;
static uint8_t* const body = net_frame + ETHERNET_SIZE + IP6_SIZE;

static const struct NetAddress none = { 0 };
static const struct NetAddress local_network = { { 0xFE, 0x80 } };
static const struct NetAddress everyone = { { 0xFF, 2, [15] = 1 } };
static const struct NetAddress all_routers = { { 0xFF, 2, [15] = 2 } };
static const struct NetAddress group_listeners = { { 0xFF, 2, [15] = 22 } };

// Questions about an address go to a group that almost only that computer is in.
static struct NetAddress get_group(struct NetAddress address) {
    struct NetAddress group = { { 0xFF, 2, [11] = 1, [12] = 0xFF } };

    memcpy(group.bytes + 13, address.bytes + 13, 3);
    return group;
}

static void get_group_mac(struct NetAddress group, uint8_t mac[6]) {
    mac[0] = 0x33;
    mac[1] = 0x33;
    memcpy(mac + 2, group.bytes + 12, 4);
}

// Like 192.168: these can't be used on the internet.
static bool is_private(struct NetAddress address) {
    return (address.bytes[0] & 0xFE) == 0xFC || (address.bytes[0] == 0xFE && address.bytes[1] >= 0xC0);
}

// ---- Sending ----

static uint16_t get_checksum(struct NetAddress from, struct NetAddress to, uint8_t protocol, const uint8_t* data, uint32_t length) {
    uint32_t sum = net_add_to_sum(protocol + length, from.bytes, sizeof(from.bytes));

    return net_finish_sum(net_add_to_sum(net_add_to_sum(sum, to.bytes, sizeof(to.bytes)), data, length));
}

static void write_header(struct NetAddress from, struct NetAddress to, uint8_t protocol, uint32_t length, uint8_t hop_limit) {
    memset(header, 0, 8);
    header[0] = 0x60; // version 6
    set16(header + 4, length);
    header[6] = protocol;
    header[7] = hop_limit;
    memcpy(header + 8, from.bytes, sizeof(from.bytes));
    memcpy(header + 24, to.bytes, sizeof(to.bytes));
}

// Send the message that is in the body already.
static bool send_icmp(const uint8_t mac[6], struct NetAddress from, struct NetAddress to, uint32_t length, uint8_t hop_limit) {
    set16(body + 2, 0);
    set16(body + 2, get_checksum(from, to, PROTOCOL_ICMP6, body, length));
    write_header(from, to, PROTOCOL_ICMP6, length, hop_limit);
    return net_send_frame(mac, TYPE_IP6, IP6_SIZE + length);
}

static bool send_to_group(struct NetAddress from, struct NetAddress group, uint32_t length) {
    uint8_t mac[6];

    get_group_mac(group, mac);
    return send_icmp(mac, from, group, length, OWN_NETWORK_HOPS);
}

static uint32_t add_mac(uint32_t length, uint8_t option) {
    struct NetworkCard* card = net_card();

    body[length] = option;
    body[length + 1] = 1; // times 8 bytes
    if (card != NULL) {
        memcpy(body + length + 2, card->mac, 6);
    }
    return length + 8;
}

// from is none to ask if our own new address is free.
static bool send_question(struct NetAddress from, struct NetAddress target) {
    uint32_t length = 24;

    memset(body, 0, 8);
    body[0] = ICMP_NEIGHBOUR_QUESTION;
    memcpy(body + 8, target.bytes, sizeof(target.bytes));
    if (!net_is_none(from)) {
        length = add_mac(length, OPTION_SENDER_MAC);
    }
    return send_to_group(from, get_group(target), length);
}

static bool ask_neighbour(struct NetAddress address) {
    return send_question(ip6_our_address(address), address);
}

static struct NetAddress get_local() {
    return own[0].state == OWN_READY ? own[0].address : none;
}

static void ask_for_router() {
    struct NetAddress from = get_local();

    memset(body, 0, 8);
    body[0] = ICMP_ROUTER_QUESTION;
    send_to_group(from, all_routers, net_is_none(from) ? 8 : add_mac(8, OPTION_SENDER_MAC));
}

// Switches may only send us the questions of groups that we say we are in.
static void report_groups(uint8_t kind) {
    static const uint8_t options[8] = { PROTOCOL_ICMP6, 0, 5, 2, 0, 0, 1, 0 }; // "routers must look at this"
    struct NetAddress from = get_local();
    uint8_t* report = body + sizeof(options);
    uint32_t length = ICMP_SIZE;
    uint16_t count = 0;
    uint8_t mac[6];

    memset(report, 0, ICMP_SIZE);
    for (int i = 0; i < MOST_OWN; i++) {
        if (own[i].state != OWN_NONE) {
            struct NetAddress group = get_group(own[i].address);

            set32(report + length, (uint32_t) kind << 24);
            memcpy(report + length + 4, group.bytes, sizeof(group.bytes));
            length += 20;
            count++;
        }
    }
    report[0] = ICMP_GROUP_REPORT;
    set16(report + 6, count);
    set16(report + 2, get_checksum(from, group_listeners, PROTOCOL_ICMP6, report, length));
    memcpy(body, options, sizeof(options));
    write_header(from, group_listeners, PART_HOPS, sizeof(options) + length, 1);
    get_group_mac(group_listeners, mac);
    net_send_frame(mac, TYPE_IP6, IP6_SIZE + sizeof(options) + length);
}

// ---- Our own addresses ----

// The second half doesn't simply contain the number of the card, because then everyone could
// follow a laptop from one network to the next.
static struct NetAddress make_address(struct NetAddress network, int tries) {
    struct NetworkCard* card = net_card();
    uint8_t data[15] = { 0 };
    uint8_t hash[SHA256_SIZE];

    memcpy(data, network.bytes, 8);
    if (card != NULL) {
        memcpy(data + 8, card->mac, 6);
    }
    data[14] = tries;
    sha256(data, sizeof(data), hash);
    memcpy(network.bytes + 8, hash, 8);
    return network;
}

static void check_address(int place) {
    own[place].state = OWN_CHECKING;
    own[place].ready_at = timer_ms() + CHECK_TIME;
    report_groups(GROUP_JOIN);
    send_question(none, own[place].address);
}

static void add_address(int place, struct NetAddress address, uint32_t bits, uint64_t best_until, uint64_t until) {
    memset(&own[place], 0, sizeof(own[place]));
    own[place].address = address;
    own[place].bits = bits;
    own[place].best_until = best_until;
    own[place].until = until;
    check_address(place);
}

static void address_is_taken(int place) {
    if (own[place].is_chosen || ++own[place].tries == MAKE_TRIES) {
        own[place].state = OWN_TAKEN;
        return;
    }
    own[place].address = make_address(own[place].address, own[place].tries);
    check_address(place);
}

static int find_own(struct NetAddress address) {
    for (int i = 0; i < MOST_OWN; i++) {
        if (own[i].state != OWN_NONE && net_is_same(own[i].address, address)) {
            return i;
        }
    }
    return -1;
}

bool ip6_is_ours(struct NetAddress address) {
    int place = find_own(address);

    return place >= 0 && own[place].state == OWN_READY;
}

static uint32_t count_equal_bits(struct NetAddress a, struct NetAddress b) {
    uint32_t bits = 0;

    while (bits < 128 && net_is_in_network(a, b, bits + 1)) {
        bits++;
    }
    return bits;
}

struct NetAddress ip6_our_address(struct NetAddress to) {
    struct NetAddress best = none;
    uint32_t best_score = 0;

    if (net_is_loop(to) || ip6_is_ours(to)) {
        return to;
    }
    if (net_is_link_local(to) || net_is_multicast(to)) {
        return get_local();
    }
    for (int i = 1; i < MOST_OWN; i++) {
        if (own[i].state != OWN_READY) {
            continue;
        }
        uint32_t score = 1 + count_equal_bits(own[i].address, to) + (timer_ms() < own[i].best_until ? 200 : 0)
            + (is_private(own[i].address) == is_private(to) ? 400 : 0);
        if (score > best_score) {
            best = own[i].address;
            best_score = score;
        }
    }
    return best;
}

bool ip6_has_address() {
    return !net_is_none(ip6_our_address((struct NetAddress) { { 0x20, 1 } }));
}

// ---- Networks and routers ----

static bool is_valid(const struct Known* known) {
    return !net_is_none(known->address) && timer_ms() < known->until;
}

// Keep it until then, which can also be now. Without a free place, it is ignored.
static void remember(struct Known* list, int size, struct NetAddress address, uint32_t bits, uint64_t until) {
    struct Known* place = NULL;

    for (int i = size - 1; i >= 0; i--) {
        bool is_used = is_valid(&list[i]);

        if (is_used && net_is_same(list[i].address, address) && list[i].bits == bits) {
            list[i].until = until;
            return;
        }
        if (!is_used) {
            place = &list[i];
        }
    }
    if (place != NULL) {
        *place = (struct Known) { address, bits, until };
    }
}

static struct Known* find_router() {
    for (int i = 0; i < MOST_ROUTERS; i++) {
        if (is_valid(&routers[i])) {
            return &routers[i];
        }
    }
    return NULL;
}

bool ip6_has_router() {
    return find_router() != NULL;
}

static bool is_near(struct NetAddress address) {
    if (net_is_link_local(address) || net_is_multicast(address)) {
        return true;
    }
    for (int i = 0; i < MOST_NETWORKS; i++) {
        if (is_valid(&networks[i]) && net_is_in_network(address, networks[i].address, networks[i].bits)) {
            return true;
        }
    }
    return false;
}

bool ip6_can_reach(struct NetAddress address) {
    return net_is_loop(address) || (!net_is_none(ip6_our_address(address)) && (is_near(address) || ip6_has_router()));
}

bool ip6_is_good_for(struct NetAddress address) {
    return ip6_can_reach(address) && is_private(ip6_our_address(address)) == is_private(address);
}

static enum NetResult look_for_mac(struct NetAddress to, uint8_t mac[6]) {
    if (net_is_multicast(to)) {
        get_group_mac(to, mac);
        return NET_OK;
    }
    if (is_near(to)) {
        return net_look_for_neighbour(to, ask_neighbour, mac);
    }

    struct Known* router = find_router();
    if (router == NULL) {
        return NET_UNREACHABLE;
    }
    enum NetResult result = net_look_for_neighbour(router->address, ask_neighbour, mac);
    if (result == NET_UNREACHABLE) {
        // it is gone, so the other one is next
        struct Known old = routers[0];

        routers[0] = routers[1];
        routers[1] = old;
    }
    return result;
}

uint32_t ip6_most_data(struct NetAddress to) {
    bool is_here = net_is_loop(to) || ip6_is_ours(to);

    // Somewhere on the way, there can be a network with smaller packets. These always fit, so
    // we never have to find out.
    return (is_here ? MOST_MTU : is_near(to) ? mtu : LEAST_MTU) - IP6_SIZE;
}

enum NetResult ip6_try_send(struct NetAddress from, struct NetAddress to, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place) {
    bool is_here = net_is_loop(to) || ip6_is_ours(to);
    uint8_t mac[6];

    if (length > (is_here ? MOST_MTU : mtu) - IP6_SIZE) {
        return NET_SEND_FAILED;
    }
    if (!is_here) {
        if (net_card() == NULL) {
            return NET_NO_CARD;
        }
        if (net_is_none(from)) {
            return NET_UNREACHABLE;
        }
        if (!ip6_is_ours(from)) {
            return NET_CLOSED; // it was ours when this started
        }
        enum NetResult result = look_for_mac(to, mac);
        if (result != NET_OK) {
            return result;
        }
    }

    memcpy(body, packet, length);
    set16(body + checksum_place, 0);
    uint16_t checksum = get_checksum(from, to, protocol, body, length);
    set16(body + checksum_place, checksum == 0 ? 0xFFFF : checksum); // as for IPv4
    write_header(from, to, protocol, length, hops);
    if (is_here) {
        net_loop_frame(IP6_SIZE + length);
        return NET_OK;
    }
    return net_send_frame(mac, TYPE_IP6, IP6_SIZE + length) ? NET_OK : NET_SEND_FAILED;
}

// ---- Starting ----

void ip6_stop() {
    is_on = false;
    memset(own, 0, sizeof(own));
    memset(networks, 0, sizeof(networks));
    memset(routers, 0, sizeof(routers));
    memset(servers, 0, sizeof(servers));
}

void ip6_start() {
    if (is_on || net_setup.ip6_mode == IP6_OFF || net_card() == NULL) {
        return;
    }
    is_on = true;
    has_heard = false;
    started_at = last_work = next_ask = timer_ms();
    asks = 0;
    mtu = MOST_MTU;
    hops = USUAL_HOPS;
    add_address(0, make_address(local_network, 0), 64, FOREVER, FOREVER);
    if (net_setup.ip6_mode == IP6_MANUAL) {
        remember(networks, MOST_NETWORKS, net_setup.ip6_address, net_setup.ip6_bits, FOREVER);
        remember(routers, MOST_ROUTERS, net_setup.ip6_router, 0, FOREVER);
        add_address(1, net_setup.ip6_address, net_setup.ip6_bits, FOREVER, FOREVER);
        own[1].is_chosen = true;
        asks = MOST_ASKS;
    }
}

bool ip6_is_settling() {
    for (int i = 0; i < MOST_OWN; i++) {
        if (own[i].state == OWN_CHECKING) {
            return true;
        }
    }
    return is_on && net_setup.ip6_mode == IP6_AUTOMATIC && !has_heard && timer_ms() - started_at < FIRST_ANSWER_TIME;
}

void ip6_work() {
    uint64_t now = timer_ms();

    if (!is_on) {
        return;
    }
    // Without a program that uses the network, nobody was listening to the router.
    if (now - last_work > LONG_PAUSE && net_setup.ip6_mode == IP6_AUTOMATIC) {
        asks = 0;
        next_ask = now;
    }
    last_work = now;

    for (int i = 0; i < MOST_OWN; i++) {
        if (own[i].state == OWN_CHECKING && now >= own[i].ready_at) {
            own[i].state = OWN_READY;
        }
        if (own[i].state != OWN_NONE && now >= own[i].until) {
            own[i].state = OWN_NONE;
            has_heard = false; // worth waiting for the next one
            started_at = now;
        }
    }
    if (asks < MOST_ASKS && now >= next_ask) {
        next_ask = now + (asks == 0 ? ASK_AGAIN : ASK_LATER);
        asks++;
        ask_for_router();
    }
}

void ip6_get_details(struct Ip6Details* details) {
    const struct Known* router = find_router();
    int count = 0;

    memset(details, 0, sizeof(*details));
    details->local = get_local();
    details->address = ip6_our_address((struct NetAddress) { { 0x20, 1 } });
    if (!net_is_none(details->address)) {
        details->bits = own[find_own(details->address)].bits;
    }
    if (router != NULL) {
        details->router = router->address;
    }
    for (int i = 0; i < MOST_SERVERS; i++) {
        if (is_valid(&servers[i])) {
            details->name_servers[count++] = servers[i].address;
        }
    }
    details->is_taken = own[1].state == OWN_TAKEN;
}

// ---- Receiving ----
// Everything here comes from the network, so check every length before using it.

static uint64_t get_end(uint32_t seconds) {
    return seconds == UINT32_MAX ? FOREVER : timer_ms() + (uint64_t) seconds * 1000;
}

// Options are all at least 8 bytes, and never go past the end.
static bool are_options_fine(const uint8_t* options, uint32_t length) {
    while (length > 0) {
        if (length < 8 || options[1] == 0 || options[1] * 8u > length) {
            return false;
        }
        length -= options[1] * 8;
        options += options[1] * 8;
    }
    return true;
}

static void use_network(const uint8_t* option) {
    struct NetAddress network;
    uint32_t bits = option[2];
    uint64_t until = get_end(get32(option + 4));
    uint64_t best_until = get_end(get32(option + 8));
    int place = 0;

    memcpy(network.bytes, option + 16, sizeof(network.bytes));
    if (bits > 128 || best_until > until || net_is_link_local(network) || net_is_multicast(network) || net_is_v4(network) || net_is_none(network)) {
        return;
    }
    if (option[3] & NETWORK_IS_OURS) {
        remember(networks, MOST_NETWORKS, network, bits, until);
    }
    if (!(option[3] & NETWORK_MAKE_ADDRESS) || bits != 64) {
        return;
    }

    for (int i = MOST_OWN - 1; i > 0; i--) {
        if (own[i].state == OWN_NONE) {
            place = i;
        } else if (net_is_in_network(own[i].address, network, bits)) {
            uint64_t least = timer_ms() + LEAST_LIFE;

            own[i].best_until = best_until;
            if (until >= least || until > own[i].until) {
                own[i].until = until;
            } else if (own[i].until > least) {
                own[i].until = least;
            }
            return;
        }
    }
    if (place > 0 && until > timer_ms()) {
        add_address(place, make_address(network, 0), bits, best_until, until);
    }
}

static void receive_router(struct NetAddress from, const uint8_t* data, uint32_t length) {
    if (net_setup.ip6_mode != IP6_AUTOMATIC || !net_is_link_local(from) || length < 16 || !are_options_fine(data + 16, length - 16)) {
        return;
    }
    has_heard = true;
    if (data[4] >= 32) {
        hops = data[4];
    }
    uint32_t seconds = get16(data + 6);
    remember(routers, MOST_ROUTERS, from, 0, timer_ms() + seconds * 1000);
    if (seconds > 0) {
        asks = MOST_ASKS; // that's enough
    }

    for (uint32_t i = 16; i < length; i += data[i + 1] * 8) {
        const uint8_t* option = data + i;
        uint32_t size = option[1] * 8;

        if (option[0] == OPTION_NETWORK && size == 32) {
            use_network(option);
        } else if (option[0] == OPTION_MTU && size == 8) {
            uint32_t wanted = get32(option + 4);

            mtu = wanted >= LEAST_MTU && wanted <= MOST_MTU ? wanted : mtu;
        } else if (option[0] == OPTION_NAME_SERVERS) {
            for (uint32_t j = 8; j + 16 <= size; j += 16) {
                struct NetAddress server;

                memcpy(server.bytes, option + j, sizeof(server.bytes));
                if (!net_is_none(server) && !net_is_loop(server) && !net_is_multicast(server) && !net_is_v4(server)) {
                    remember(servers, MOST_SERVERS, server, 0, get_end(get32(option + 4)));
                }
            }
        }
    }
}

static void receive_question(const uint8_t* from_mac, struct NetAddress from, const uint8_t* data, uint32_t length) {
    struct NetAddress target;
    uint8_t mac[6];

    if (length < 24 || !are_options_fine(data + 24, length - 24)) {
        return;
    }
    memcpy(target.bytes, data + 8, sizeof(target.bytes));
    int place = find_own(target);
    if (place < 0) {
        return;
    }
    if (own[place].state == OWN_CHECKING) {
        if (net_is_none(from)) {
            address_is_taken(place); // another computer wants it at the same moment
        }
        return;
    }
    if (own[place].state != OWN_READY) {
        return;
    }

    bool is_check = net_is_none(from);
    memset(body, 0, 8);
    body[0] = ICMP_NEIGHBOUR_ANSWER;
    body[4] = is_check ? ANSWER_REPLACES : ANSWER_REPLACES | ANSWER_IS_ASKED;
    memcpy(body + 8, target.bytes, sizeof(target.bytes));
    uint32_t size = add_mac(24, OPTION_TARGET_MAC);
    get_group_mac(everyone, mac);
    send_icmp(is_check ? mac : from_mac, target, is_check ? everyone : from, size, OWN_NETWORK_HOPS);
}

static void receive_answer(const uint8_t* data, uint32_t length) {
    struct NetAddress target;

    if (length < 24 || !are_options_fine(data + 24, length - 24)) {
        return;
    }
    memcpy(target.bytes, data + 8, sizeof(target.bytes));
    int place = find_own(target);
    if (place >= 0) {
        if (own[place].state == OWN_CHECKING) {
            address_is_taken(place);
        }
        return;
    }
    for (uint32_t i = 24; i < length; i += data[i + 1] * 8) {
        if (data[i] == OPTION_TARGET_MAC && !(data[i + 2] & 1)) {
            net_neighbour_answered(target, data + i + 2);
            return;
        }
    }
}

// Something we sent didn't arrive. Its start is included.
static void receive_problem(const uint8_t* data, uint32_t length) {
    const uint8_t* packet = data + ICMP_SIZE;
    struct NetAddress from;
    struct NetAddress to;

    if (length < ICMP_SIZE + IP6_SIZE + 8) {
        return;
    }
    memcpy(from.bytes, packet + 8, sizeof(from.bytes));
    memcpy(to.bytes, packet + 24, sizeof(to.bytes));
    if (!ip6_is_ours(from) || net_is_v4(to)) {
        return;
    }
    const uint8_t* inside = packet + IP6_SIZE;
    if (packet[6] == PROTOCOL_ICMP6 && inside[0] == ICMP_ECHO_REQUEST) {
        net_ping_answered(to, get16(inside + 4), get16(inside + 6), NET_UNREACHABLE);
    } else if (packet[6] == PROTOCOL_TCP) {
        connections_unreachable(from, to, inside);
    }
}

static void receive_icmp(const uint8_t* from_mac, struct NetAddress from, struct NetAddress to, const uint8_t* data, uint32_t length, uint8_t hop_limit) {
    if (length < ICMP_SIZE || get_checksum(from, to, PROTOCOL_ICMP6, data, length) != 0) {
        return;
    }

    bool is_near_sender = hop_limit == OWN_NETWORK_HOPS && data[1] == 0;
    switch (data[0]) {
        case ICMP_ROUTER_ANSWER:
            if (is_near_sender) {
                receive_router(from, data, length);
            }
            return;
        case ICMP_NEIGHBOUR_QUESTION:
            if (is_near_sender) {
                receive_question(from_mac, from, data, length);
            }
            return;
        case ICMP_NEIGHBOUR_ANSWER:
            if (is_near_sender) {
                receive_answer(data, length);
            }
            return;
        case ICMP_GROUP_QUERY:
            if (net_is_link_local(from)) {
                report_groups(GROUP_IS);
            }
            return;
    }

    if (!ip6_is_ours(to) || net_is_none(from)) {
        return;
    }
    switch (data[0]) {
        case ICMP_ECHO_REQUEST:
            if (data[1] == 0 && length <= mtu - IP6_SIZE && (from_mac == NULL || firewall_answers_ping())) {
                memcpy(body, data, length);
                body[0] = ICMP_ECHO_REPLY;
                send_icmp(from_mac, to, from, length, hops);
            }
            return;
        case ICMP_ECHO_REPLY:
            net_ping_answered(from, get16(data + 4), get16(data + 6), NET_OK);
            return;
        case ICMP_UNREACHABLE:
        case ICMP_TIME_EXCEEDED:
        case ICMP_BAD_HEADER:
            receive_problem(data, length);
            return;
    }
}

static bool is_for_us(struct NetAddress to) {
    if (net_is_same(to, everyone)) {
        return true;
    }
    for (int i = 0; i < MOST_OWN; i++) {
        if (own[i].state != OWN_NONE && (net_is_same(to, own[i].address) || net_is_same(to, get_group(own[i].address)))) {
            return true;
        }
    }
    return false;
}

// Go past what we have no use for. False if the packet is broken, or only a piece of one.
static bool skip_parts(const uint8_t** data, uint32_t* length, uint8_t* kind) {
    while (*kind == PART_HOPS || *kind == PART_ROUTING || *kind == PART_OPTIONS || *kind == PART_PIECE) {
        const uint8_t* part = *data;

        if (*length < 8) {
            return false;
        }
        uint32_t size = *kind == PART_PIECE ? 8 : (part[1] + 1) * 8;
        if (size > *length || (*kind == PART_ROUTING && part[3] != 0) || (*kind == PART_PIECE && (get16(part + 2) & 0xFFF9) != 0)) {
            return false;
        }
        *kind = part[0];
        *data += size;
        *length -= size;
    }
    return true;
}

void ip6_receive(const uint8_t* from_mac, const uint8_t* packet, uint32_t space) {
    struct NetAddress from;
    struct NetAddress to;

    if (space < IP6_SIZE || packet[0] >> 4 != 6 || get16(packet + 4) > space - IP6_SIZE || (from_mac != NULL && !is_on)) {
        return;
    }
    uint32_t length = get16(packet + 4);
    uint8_t kind = packet[6];
    const uint8_t* data = packet + IP6_SIZE;
    memcpy(from.bytes, packet + 8, sizeof(from.bytes));
    memcpy(to.bytes, packet + 24, sizeof(to.bytes));

    // Others can't be this computer, and nobody can pretend to be from IPv4.
    if (from_mac != NULL && (net_is_loop(from) || ip6_is_ours(from) || net_is_v4(from) || net_is_multicast(from) || !is_for_us(to))) {
        return;
    }
    if (!skip_parts(&data, &length, &kind)) {
        return;
    }
    if (kind == PROTOCOL_ICMP6 && from_mac != NULL) {
        receive_icmp(from_mac, from, to, data, length, packet[7]);
        return;
    }
    if (net_is_none(from) || (from_mac != NULL && !ip6_is_ours(to))) {
        return;
    }
    if (kind == PROTOCOL_UDP && length >= UDP_HEADER_SIZE) {
        uint32_t size = get16(data + 4);

        if (size >= UDP_HEADER_SIZE && size <= length && size - UDP_HEADER_SIZE <= UDP_MAX_DATA && get16(data + 6) != 0
            && get_checksum(from, to, PROTOCOL_UDP, data, size) == 0) {
            udp_packet(from, to, data, size);
        }
    } else if (kind == PROTOCOL_TCP && get_checksum(from, to, PROTOCOL_TCP, data, length) == 0) {
        connections_packet(from, to, data, length);
    }
}
