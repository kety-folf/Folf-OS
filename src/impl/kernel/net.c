#include "net.h"
#include "bytes.h"
#include "connections.h"
#include "firewall.h"
#include "dhcp.h"
#include "dns.h"
#include "ip6.h"
#include "net_frames.h"
#include "network_cards.h"
#include "string.h"
#include "timer.h"
#include "udp.h"

#include <stddef.h>

#define IP_SIZE 20
#define ICMP_SIZE 8
#define ARP_SIZE 28
#define MIN_FRAME_SIZE 60

#define PROTOCOL_ICMP 1

#define ARP_REQUEST 1
#define ARP_REPLY 2
#define ICMP_ECHO_REPLY 0
#define ICMP_UNREACHABLE 3
#define ICMP_ECHO_REQUEST 8
#define ICMP_TIME_EXCEEDED 11
#define PROTOCOL_ICMP6 58
#define ICMP6_ECHO_REQUEST 128

#define MAX_PACKETS_PER_POLL 64
#define PING_TIMEOUT 2000
#define LINK_TIMEOUT 4000
#define RENEW_AGAIN 60000
#define WITHOUT_IP4_TIME (10 * 60 * 1000) // until we ask for an IPv4 address again
#define WITHOUT_IP6_TIME (10 * 60 * 1000) // after it didn't work
#define ARP_TIMEOUT 1000
#define ARP_TRIES 3
#define ARP_KEEP_TIME (60 * 1000)
#define ARP_ASK_TIME 5000 // forget a question after this
#define NUM_NEIGHBOURS 32
#define LOOP_SIZE 64
#define LINK_TIME 500 // from one look at the cable to the next

struct NetSettings net_settings;
struct NetSetup net_setup = { .computer_name = "folf-os" };

static struct NetworkCard* current_card = NULL;
static uint8_t received[RECEIVE_SIZE];
uint8_t net_frame[FRAME_SIZE];
static uint16_t next_packet_id = 0;
static uint64_t last_look = 0; // at the cable
static bool is_asking = false; // for an address, so the old one is gone for a moment
static bool has_started = false; // did anything need the network yet?
static uint64_t ask_again_at = 0; // for an IPv4 address, if there is only IPv6
static uint64_t no_ip6_until = 0;

// Packets from this computer to itself never go to the card. They wait here until the
// next net_poll(). If it is full, they get lost, as on a real network.
static struct {
    uint32_t length;
    uint8_t data[FRAME_SIZE - ETHERNET_SIZE];
} loop[LOOP_SIZE];
static uint32_t loop_start = 0;
static uint32_t loop_count = 0;

static const uint8_t broadcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

// Computers on our own network whose card addresses we know, or have asked for.
struct Neighbour {
    struct NetAddress address;
    bool is_known;
    int tries;
    uint64_t asked_at;
    uint8_t mac[6];
    uint64_t expires_at;
};
static struct Neighbour neighbours[NUM_NEIGHBOURS];

// The ping we are waiting for.
static struct {
    bool is_waiting;
    enum NetResult result;
    struct NetAddress address;
    uint16_t id;
    uint16_t number;
} ping;

const char* net_error(enum NetResult result) {
    switch (result) {
        case NET_OK: return "OK";
        case NET_NO_CARD: return "no supported network card found";
        case NET_NO_CABLE: return "the network cable is not connected";
        case NET_NO_ADDRESS: return "the network did not give us an address";
        case NET_NO_NAME_SERVER: return "the network has no name server; use a number like 8.8.8.8";
        case NET_BAD_NAME: return "not a valid address";
        case NET_NAME_NOT_FOUND: return "there is no computer with this name";
        case NET_UNREACHABLE: return "can't be reached";
        case NET_TIMEOUT: return "no answer";
        case NET_SEND_FAILED: return "the network card could not send";
        case NET_REFUSED: return "nothing is listening there";
        case NET_CLOSED: return "the connection was lost";
        case NET_STOPPED: return "stopped";
        case NET_NOT_SECURE: return "could not make a secure connection";
        case NET_WAITING: return "still looking for the other computer";
        case NET_BLOCKED: return "the firewall blocks that";
    }

    return "unknown error";
}

uint32_t net_random() {
    static uint64_t state = 0;
    uint32_t low, high;

    // mix in the CPU's cycle counter, which changes too fast to guess
    __asm__ volatile ("rdtsc" : "=a"(low), "=d"(high));
    state = (state ^ ((uint64_t) high << 32 | low)) + 0x9E3779B97F4A7C15;

    uint64_t value = state;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EB;
    return value >> 32;
}

// ---- Checksums ----

uint32_t net_add_to_sum(uint32_t sum, const uint8_t* data, uint32_t length) {
    for (uint32_t i = 0; i + 1 < length; i += 2) {
        sum += get16(data + i);
    }
    if (length % 2 == 1) {
        sum += data[length - 1] << 8;
    }

    return sum;
}

uint16_t net_finish_sum(uint32_t sum) {
    while (sum > 0xFFFF) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }

    return ~sum;
}

// UDP and TCP checksums also cover the addresses.
static uint16_t full_checksum(uint8_t protocol, uint32_t from, uint32_t to, const uint8_t* packet, uint32_t length) {
    uint32_t sum = protocol + length;

    sum += (from >> 16) + (from & 0xFFFF) + (to >> 16) + (to & 0xFFFF);
    return net_finish_sum(net_add_to_sum(sum, packet, length));
}

// ---- Sending ----

// Send what is in net_frame, after adding the Ethernet header.
bool net_send_frame(const uint8_t to[6], uint16_t type, uint32_t data_length) {
    uint32_t length = ETHERNET_SIZE + data_length;

    if (current_card == NULL) {
        return false; // it was pulled out
    }
    memcpy(net_frame, to, 6);
    memcpy(net_frame + 6, current_card->mac, 6);
    set16(net_frame + 12, type);

    if (length < MIN_FRAME_SIZE) {
        memset(net_frame + length, 0, MIN_FRAME_SIZE - length);
        length = MIN_FRAME_SIZE;
    }

    return current_card->send(current_card, net_frame, length);
}

static void write_ip_header(uint32_t from, uint32_t to, uint8_t protocol, uint32_t data_length) {
    uint8_t* ip = net_frame + ETHERNET_SIZE;

    memset(ip, 0, IP_SIZE);
    ip[0] = 0x45; // version 4, 5 * 4 byte header
    set16(ip + 2, IP_SIZE + data_length);
    set16(ip + 4, next_packet_id++);
    set16(ip + 6, 0x4000); // don't split into pieces
    ip[8] = 64; // how many routers it can go through
    ip[9] = protocol;
    set32(ip + 12, from);
    set32(ip + 16, to);
    set16(ip + 10, net_finish_sum(net_add_to_sum(0, ip, IP_SIZE)));
}

// Send the data already placed in frame after the space for the IP header.
static bool send_ip(const uint8_t to_mac[6], uint32_t to, uint8_t protocol, uint32_t data_length) {
    write_ip_header(net_settings.address, to, protocol, data_length);
    return net_send_frame(to_mac, TYPE_IP, IP_SIZE + data_length);
}

static bool send_arp(uint16_t operation, const uint8_t to_mac[6], const uint8_t target_mac[6], uint32_t target) {
    uint8_t* arp = net_frame + ETHERNET_SIZE;

    if (current_card == NULL) {
        return false;
    }
    set16(arp, 1); // Ethernet
    set16(arp + 2, TYPE_IP);
    arp[4] = 6; // address sizes
    arp[5] = 4;
    set16(arp + 6, operation);
    memcpy(arp + 8, current_card->mac, 6);
    set32(arp + 14, net_settings.address);
    memcpy(arp + 18, target_mac, 6);
    set32(arp + 24, target);

    return net_send_frame(to_mac, TYPE_ARP, ARP_SIZE);
}

// ---- Neighbours ----

static struct Neighbour* find_neighbour(struct NetAddress address) {
    for (int i = 0; i < NUM_NEIGHBOURS; i++) {
        if (net_is_same(neighbours[i].address, address) && timer_ms() < neighbours[i].expires_at) {
            return &neighbours[i];
        }
    }

    return NULL;
}

// Use its old place, or else the one that expires first.
static struct Neighbour* make_neighbour(struct NetAddress address) {
    struct Neighbour* place = &neighbours[0];

    for (int i = 0; i < NUM_NEIGHBOURS; i++) {
        if (net_is_same(neighbours[i].address, address)) {
            place = &neighbours[i];
            break;
        }
        if (neighbours[i].expires_at < place->expires_at) {
            place = &neighbours[i];
        }
    }

    *place = (struct Neighbour) { .address = address };
    return place;
}

enum NetResult net_look_for_neighbour(struct NetAddress address, bool (*ask)(struct NetAddress address), uint8_t mac[6]) {
    struct Neighbour* neighbour = find_neighbour(address);

    if (neighbour != NULL && neighbour->is_known) {
        memcpy(mac, neighbour->mac, 6);
        return NET_OK;
    }
    if (neighbour == NULL) {
        neighbour = make_neighbour(address);
    } else if (timer_ms() - neighbour->asked_at < ARP_TIMEOUT) {
        return NET_WAITING;
    }
    if (neighbour->tries == ARP_TRIES) {
        neighbour->expires_at = 0; // the next one may try again
        return NET_UNREACHABLE;
    }
    neighbour->tries++;
    neighbour->asked_at = timer_ms();
    neighbour->expires_at = timer_ms() + ARP_ASK_TIME;
    return ask(address) ? NET_WAITING : NET_SEND_FAILED;
}

// Only believe answers to questions we asked.
void net_neighbour_answered(struct NetAddress address, const uint8_t mac[6]) {
    struct Neighbour* neighbour = find_neighbour(address);

    if (neighbour != NULL && !neighbour->is_known) {
        neighbour->is_known = true;
        memcpy(neighbour->mac, mac, 6);
        neighbour->expires_at = timer_ms() + ARP_KEEP_TIME;
    }
}

static bool ask_with_arp(struct NetAddress address) {
    static const uint8_t unknown_mac[6] = { 0 };

    return send_arp(ARP_REQUEST, broadcast_mac, unknown_mac, net_v4_number(address));
}

// Find which card address to send a packet to, asking the network if needed. Returns
// NET_WAITING if it hasn't answered yet.
static enum NetResult look_for_mac(uint32_t address, uint8_t mac[6]) {
    if (address == IP_BROADCAST) {
        memcpy(mac, broadcast_mac, 6);
        return NET_OK;
    }
    if (current_card == NULL) {
        return NET_NO_CARD;
    }
    if (net_settings.address == 0) {
        return NET_NO_ADDRESS;
    }

    // anything outside our network goes through the gateway
    if ((address & net_settings.mask) != (net_settings.address & net_settings.mask)) {
        address = net_settings.gateway;
        if (address == 0) {
            return NET_UNREACHABLE;
        }
    }

    return net_look_for_neighbour(net_v4(address), ask_with_arp, mac);
}

// ---- Receiving ----
// Everything here comes from the network, so check every length before using it.

static void receive_arp(const uint8_t* arp, uint32_t length) {
    if (length < ARP_SIZE || get16(arp) != 1 || get16(arp + 2) != TYPE_IP || arp[4] != 6 || arp[5] != 4) {
        return;
    }

    uint16_t operation = get16(arp + 6);
    const uint8_t* sender_mac = arp + 8;
    uint32_t sender = get32(arp + 14);
    uint32_t target = get32(arp + 24);

    if (net_settings.address == 0 || target != net_settings.address || sender == 0 || (sender_mac[0] & 1)) {
        return;
    }

    if (operation == ARP_REQUEST) {
        send_arp(ARP_REPLY, sender_mac, sender_mac, sender);
    } else if (operation == ARP_REPLY) {
        net_neighbour_answered(net_v4(sender), sender_mac);
    }
}

void net_ping_answered(struct NetAddress address, uint16_t id, uint16_t number, enum NetResult result) {
    if (ping.is_waiting && net_is_same(address, ping.address) && id == ping.id && number == ping.number) {
        ping.is_waiting = false;
        ping.result = result;
    }
}

static void receive_icmp(const uint8_t* from_mac, uint32_t from, uint32_t to, const uint8_t* icmp, uint32_t length) {
    if (length < ICMP_SIZE || net_finish_sum(net_add_to_sum(0, icmp, length)) != 0) {
        return;
    }

    if (icmp[0] == ICMP_ECHO_REQUEST && icmp[1] == 0) {
        // answer pings sent to us, but not to everyone
        if (!firewall_answers_ping() || net_settings.address == 0 || to != net_settings.address || length > FRAME_SIZE - ETHERNET_SIZE - IP_SIZE) {
            return;
        }

        uint8_t* reply = net_frame + ETHERNET_SIZE + IP_SIZE;
        memcpy(reply, icmp, length);
        reply[0] = ICMP_ECHO_REPLY;
        set16(reply + 2, 0);
        set16(reply + 2, net_finish_sum(net_add_to_sum(0, reply, length)));
        send_ip(from_mac, from, PROTOCOL_ICMP, length);
        return;
    }

    if (icmp[0] == ICMP_ECHO_REPLY) {
        net_ping_answered(net_v4(from), get16(icmp + 4), get16(icmp + 6), NET_OK);
    } else if (icmp[0] == ICMP_UNREACHABLE || icmp[0] == ICMP_TIME_EXCEEDED) {
        // errors include the start of the packet that caused them
        const uint8_t* ip = icmp + ICMP_SIZE;
        uint32_t left = length - ICMP_SIZE;
        uint32_t header = left > 0 ? (ip[0] & 0x0F) * 4 : 0;

        if (header < IP_SIZE || left < header + ICMP_SIZE || ip[9] != PROTOCOL_ICMP) {
            return;
        }
        net_ping_answered(net_v4(get32(ip + 16)), get16(ip + header + 4), get16(ip + header + 6), NET_UNREACHABLE);
    }
}

static void receive_udp(uint32_t from, uint32_t to, const uint8_t* packet, uint32_t space) {
    if (space < UDP_HEADER_SIZE) {
        return;
    }

    uint32_t length = get16(packet + 4);
    if (length < UDP_HEADER_SIZE || length > space || length - UDP_HEADER_SIZE > UDP_MAX_DATA) {
        return;
    }

    // a checksum of 0 means it wasn't used
    if (get16(packet + 6) == 0 || full_checksum(PROTOCOL_UDP, from, to, packet, length) == 0) {
        udp_packet(net_v4(from), net_v4(to), packet, length);
    }
}

static bool is_for_loop(uint32_t address) {
    return address >> 24 == NET_THIS_COMPUTER >> 24 || (address != 0 && address == net_settings.address);
}

// from_mac is NULL if it comes from this computer.
static void receive_ip(const uint8_t* from_mac, const uint8_t* ip, uint32_t space) {
    if (space < IP_SIZE || ip[0] >> 4 != 4) {
        return;
    }

    uint32_t header = (ip[0] & 0x0F) * 4;
    uint32_t length = get16(ip + 2);
    if (header < IP_SIZE || length < header || length > space || net_finish_sum(net_add_to_sum(0, ip, header)) != 0) {
        return;
    }

    // we don't join packets that were split into pieces
    if (get16(ip + 6) & 0x3FFF) {
        return;
    }

    // without an address yet, take anything sent to our card
    uint32_t from = get32(ip + 12);
    uint32_t to = get32(ip + 16);
    uint32_t network_broadcast = net_settings.address | ~net_settings.mask;
    if (from_mac != NULL) {
        if (net_settings.address != 0 && to != net_settings.address && to != IP_BROADCAST && to != network_broadcast) {
            return;
        }
        // others can't be this computer
        if (is_for_loop(from) || to >> 24 == NET_THIS_COMPUTER >> 24) {
            return;
        }
    }

    if (ip[9] == PROTOCOL_ICMP && from_mac != NULL) {
        receive_icmp(from_mac, from, to, ip + header, length - header);
    } else if (ip[9] == PROTOCOL_UDP) {
        receive_udp(from, to, ip + header, length - header);
    } else if (ip[9] == PROTOCOL_TCP) {
        if (full_checksum(PROTOCOL_TCP, from, to, ip + header, length - header) == 0) {
            connections_packet(net_v4(from), net_v4(to), ip + header, length - header);
        }
    }
}

static void poll_loop() {
    // not what is added meanwhile, so that this always ends
    for (uint32_t left = loop_count; left > 0; left--) {
        uint32_t place = loop_start;

        if (loop[place].length > 0 && loop[place].data[0] >> 4 == 6) {
            ip6_receive(NULL, loop[place].data, loop[place].length);
        } else {
            receive_ip(NULL, loop[place].data, loop[place].length);
        }
        loop_start = (loop_start + 1) % LOOP_SIZE;
        loop_count--;
    }
}

// The cable can be plugged in somewhere else, where the address is wrong. So ask again after
// it was out.
static void look_at_cable() {
    if (timer_ms() - last_look < LINK_TIME) {
        return;
    }
    last_look = timer_ms();
    if (current_card->has_link(current_card)) {
        if (has_started) {
            ip6_start();
        }
        return;
    }
    ip6_stop();
    ask_again_at = 0;
    if (!net_setup.is_manual && net_settings.address != 0) {
        net_settings.renew_at = 0;
    }
}

static void poll_card() {
    if (current_card == NULL) {
        return;
    }
    look_at_cable();

    // stop using an address that is no longer ours
    if (net_settings.address != 0 && timer_ms() >= net_settings.expires_at) {
        memset(&net_settings, 0, sizeof(net_settings));
    }

    for (int i = 0; i < MAX_PACKETS_PER_POLL; i++) {
        uint32_t length = current_card->receive(current_card, received);

        if (length == 0) {
            return;
        }
        if (length < ETHERNET_SIZE) {
            continue;
        }
        uint16_t type = get16(received + 12);
        bool is_for_group = type == TYPE_IP6 && received[0] == 0x33 && received[1] == 0x33;
        if (memcmp(received, current_card->mac, 6) != 0 && memcmp(received, broadcast_mac, 6) != 0 && !is_for_group) {
            continue;
        }

        if (type == TYPE_ARP) {
            receive_arp(received + ETHERNET_SIZE, length - ETHERNET_SIZE);
        } else if (type == TYPE_IP) {
            receive_ip(received + 6, received + ETHERNET_SIZE, length - ETHERNET_SIZE);
        } else if (type == TYPE_IP6 && !(received[6] & 1)) {
            ip6_receive(received + 6, received + ETHERNET_SIZE, length - ETHERNET_SIZE);
        }
    }
}

void net_poll() {
    poll_card();
    ip6_work();
    poll_loop();
    connections_work();
}

// ---- Things to use ----

static void forget_addresses() {
    memset(&net_settings, 0, sizeof(net_settings));
    memset(neighbours, 0, sizeof(neighbours));
    ip6_stop();
    ask_again_at = 0;
    no_ip6_until = 0;
}

// Each card is connected to another network, as far as we know.
static void use_card(struct NetworkCard* card) {
    if (card != current_card) {
        current_card = card;
        forget_addresses();
    }
}

bool net_add_card(struct NetworkCard* card) {
    if (!network_cards_add(card)) {
        return false;
    }
    if (current_card == NULL) {
        use_card(card);
    }
    return true;
}

void net_forget_card(struct NetworkCard* card) {
    network_cards_remove(card);
    if (current_card == card) {
        use_card(network_cards_choose(NULL));
    }
}

void net_change_setup(const struct NetSetup* setup) {
    net_setup = *setup;
    forget_addresses();
}

void net_init(struct NetworkCard* card) {
    current_card = NULL;
    has_started = false;
    network_cards_clear();
    forget_addresses();
    if (card != NULL) {
        net_add_card(card);
    }
    memset(&ping, 0, sizeof(ping));
    loop_count = 0;
    udp_init();
    connections_init();
}

struct NetworkCard* net_card() {
    return current_card;
}

// Without an address for IPv4, IPv6 is enough.
bool net_is_connected() {
    return current_card != NULL && ((net_settings.address != 0 && timer_ms() < net_settings.renew_at)
        || (timer_ms() < ask_again_at && ip6_has_address()));
}

// Wait for a card with a cable. It needs a few seconds after starting.
static enum NetResult wait_for_link() {
    uint64_t start = timer_ms();

    while (true) {
        use_card(network_cards_choose(current_card));
        if (current_card == NULL) {
            return NET_NO_CARD;
        }
        if (current_card->has_link(current_card)) {
            has_started = true;
            ip6_start();
            return NET_OK;
        }
        if (timer_ms() - start > LINK_TIMEOUT || net_is_stopped()) {
            return NET_NO_CABLE;
        }
        timer_rest();
    }
}

static void use_manual_setup() {
    net_settings = (struct NetSettings) {
        .address = net_setup.address, .mask = net_setup.mask, .gateway = net_setup.gateway,
        .renew_at = UINT64_MAX, .expires_at = UINT64_MAX,
    };
}

int net_name_servers(struct NetAddress servers[NET_MOST_NAME_SERVERS]) {
    struct Ip6Details ip6;
    int count = 0;

    ip6_get_details(&ip6);
    struct NetAddress all[NET_MOST_NAME_SERVERS] = {
        net_v4(net_settings.name_server), net_v4(net_settings.other_name_server), ip6.name_servers[0], ip6.name_servers[1],
    };
    const struct NetAddress* list = net_is_none(net_setup.name_servers[0]) ? all : net_setup.name_servers;
    for (int i = 0; i < (list == all ? NET_MOST_NAME_SERVERS : 2); i++) {
        if (!net_is_none(list[i])) {
            servers[count++] = list[i];
        }
    }
    return count;
}

void net_wait_for_ip6() {
    while (ip6_is_settling() && !net_is_stopped()) {
        timer_rest();
        net_poll();
    }
}

enum NetResult net_connect() {
    uint8_t mac[6];
    enum NetResult result = wait_for_link();

    if (result != NET_OK) {
        return result;
    }
    net_poll();
    if (net_is_connected()) {
        return NET_OK;
    }
    if (net_setup.is_manual) {
        use_manual_setup();
        return NET_OK;
    }

    // if renewing fails, the old address can be used until it expires
    struct NetSettings old = net_settings;
    memset(&net_settings, 0, sizeof(net_settings));
    is_asking = true;
    memcpy(mac, current_card->mac, sizeof(mac)); // the card can disappear meanwhile
    result = dhcp_get_address(mac);
    is_asking = false;
    if (result != NET_OK && old.address != 0 && timer_ms() < old.expires_at) {
        net_settings = old;
        net_settings.renew_at = timer_ms() + RENEW_AGAIN;
        return NET_OK;
    }
    if (result != NET_OK && ip6_has_address()) {
        ask_again_at = timer_ms() + WITHOUT_IP4_TIME;
        return NET_OK;
    }

    return result;
}

bool net_is_prepared(struct NetAddress address) {
    return net_is_here(address) || (net_is_none(address) || net_is_v4(address) ? net_is_connected() : ip6_can_reach(address));
}

enum NetResult net_prepare(struct NetAddress address) {
    if (net_is_here(address)) {
        return NET_OK;
    }
    if (net_is_none(address) || net_is_v4(address)) {
        return net_connect();
    }

    enum NetResult result = wait_for_link();
    if (result != NET_OK) {
        return result;
    }
    while (!ip6_can_reach(address) && ip6_is_settling() && !net_is_stopped()) {
        timer_rest();
        net_poll();
    }
    return ip6_can_reach(address) ? NET_OK : NET_UNREACHABLE;
}

enum NetResult net_find_addresses(const char* name, struct NetAddress addresses[NET_MOST_ADDRESSES], int* count) {
    struct NetAddress found;
    enum NetResult result = NET_NAME_NOT_FOUND;
    bool has_ip4 = net_settings.address != 0;

    *count = 0;
    if (strcmp(name, "localhost") == 0) {
        addresses[(*count)++] = net_v4(NET_THIS_COMPUTER);
        return NET_OK;
    }
    if (net_read_address(name, &found)) {
        addresses[(*count)++] = found;
        return NET_OK;
    }

    if (has_ip4 || !ip6_has_address()) {
        result = dns_find(name, false, &found);
        if (result == NET_OK) {
            addresses[(*count)++] = found;
        } else if (result == NET_STOPPED || result == NET_BAD_NAME) {
            return result;
        } else {
            net_wait_for_ip6(); // it is the only hope
        }
    }
    // Networks without IPv6 don't get this question, so they aren't slower.
    if (!ip6_has_address() || (*count > 0 && !ip6_has_router())) {
        return result;
    }
    enum NetResult other_result = dns_find(name, true, &found);
    if (other_result != NET_OK) {
        return *count > 0 ? NET_OK : result == NET_NAME_NOT_FOUND ? other_result : result;
    }
    addresses[*count] = found;
    if (*count > 0 && timer_ms() >= no_ip6_until && ip6_is_good_for(found)) {
        addresses[1] = addresses[0];
        addresses[0] = found;
    }
    (*count)++;
    return NET_OK;
}

enum NetResult net_find_address(const char* name, struct NetAddress* address) {
    struct NetAddress addresses[NET_MOST_ADDRESSES];
    int count;
    enum NetResult result = net_find_addresses(name, addresses, &count);

    if (result == NET_OK) {
        *address = addresses[0];
    }
    return result;
}

bool net_should_try_next(struct NetAddress address, enum NetResult problem) {
    if (problem != NET_TIMEOUT && problem != NET_UNREACHABLE && problem != NET_REFUSED && problem != NET_CLOSED) {
        return false;
    }
    // don't wait for it each time
    if (!net_is_v4(address) && (problem == NET_TIMEOUT || problem == NET_UNREACHABLE)) {
        no_ip6_until = timer_ms() + WITHOUT_IP6_TIME;
    }
    return true;
}

enum NetResult net_ping(struct NetAddress address, uint16_t number, uint32_t* time_ms) {
    uint8_t icmp[ICMP_SIZE + 32] = { net_is_v4(address) ? ICMP_ECHO_REQUEST : ICMP6_ECHO_REQUEST };

    // a network doesn't send our own packets back to us
    if (net_is_here(address)) {
        *time_ms = 0;
        return NET_OK;
    }

    ping.address = address;
    ping.id = net_random();
    ping.number = number;
    ping.result = NET_TIMEOUT;
    ping.is_waiting = true;

    set16(icmp + 4, ping.id);
    set16(icmp + 6, number);
    for (uint32_t i = ICMP_SIZE; i < sizeof(icmp); i++) {
        icmp[i] = 'a' + i % 26;
    }

    enum NetResult result = net_send(address, net_is_v4(address) ? PROTOCOL_ICMP : PROTOCOL_ICMP6, icmp, sizeof(icmp), 2);
    uint64_t start = timer_ms(); // finding its card doesn't count
    if (result != NET_OK) {
        ping.is_waiting = false;
        return result;
    }

    while (ping.is_waiting && timer_ms() - start < PING_TIMEOUT) {
        timer_rest();
        net_poll();
    }

    ping.is_waiting = false;
    *time_ms = timer_ms() - start;
    return ping.result;
}

bool net_is_here(struct NetAddress address) {
    return net_is_loop(address) || (net_is_v4(address) ? is_for_loop(net_v4_number(address)) : ip6_is_ours(address));
}

struct NetAddress net_our_address(struct NetAddress address) {
    if (!net_is_v4(address)) {
        return ip6_our_address(address);
    }
    return net_v4(net_is_loop(address) ? NET_THIS_COMPUTER : net_settings.address);
}

uint32_t net_most_data(struct NetAddress address) {
    return net_is_v4(address) ? FRAME_SIZE - ETHERNET_SIZE - IP_SIZE : ip6_most_data(address);
}

void net_loop_frame(uint32_t length) {
    if (loop_count < LOOP_SIZE) {
        uint32_t place = (loop_start + loop_count++) % LOOP_SIZE;

        loop[place].length = length;
        memcpy(loop[place].data, net_frame + ETHERNET_SIZE, length);
    }
}

// Send to a card address that is known already.
static enum NetResult send_packet(const uint8_t mac[6], uint32_t from, uint32_t to, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place) {
    uint8_t* data = net_frame + ETHERNET_SIZE + IP_SIZE;

    memcpy(data, packet, length);
    set16(data + checksum_place, 0);
    uint16_t checksum = protocol == PROTOCOL_ICMP ? net_finish_sum(net_add_to_sum(0, data, length)) : full_checksum(protocol, from, to, data, length);
    // for UDP, 0 would mean "no checksum"; 0xFFFF counts as the same number
    set16(data + checksum_place, checksum == 0 ? 0xFFFF : checksum);

    if (!is_for_loop(to)) {
        return send_ip(mac, to, protocol, length) ? NET_OK : NET_SEND_FAILED;
    }
    write_ip_header(from, to, protocol, length);
    net_loop_frame(IP_SIZE + length);
    return NET_OK;
}

enum NetResult net_send(struct NetAddress address, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place) {
    while (true) {
        enum NetResult result;

        // without an address yet, this is how to ask for one
        if (net_v4_number(address) == IP_BROADCAST) {
            result = length > net_most_data(address) ? NET_SEND_FAILED
                : send_packet(broadcast_mac, net_settings.address, IP_BROADCAST, protocol, packet, length, checksum_place);
        } else {
            result = net_try_send(net_our_address(address), address, protocol, packet, length, checksum_place);
        }
        if (result != NET_WAITING) {
            return result;
        }
        timer_rest();
        net_poll();
    }
}

static enum NetResult try_send(uint32_t from, uint32_t to, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place) {
    uint8_t mac[6];

    if (length > FRAME_SIZE - ETHERNET_SIZE - IP_SIZE) {
        return NET_SEND_FAILED;
    }
    if (is_asking && from >> 24 != NET_THIS_COMPUTER >> 24) {
        return NET_WAITING;
    }
    if (from != net_v4_number(net_our_address(net_v4(to)))) {
        return NET_CLOSED; // we got another address since it started
    }
    enum NetResult result = is_for_loop(to) ? NET_OK : look_for_mac(to, mac);
    return result == NET_OK ? send_packet(mac, from, to, protocol, packet, length, checksum_place) : result;
}

enum NetResult net_try_send(struct NetAddress from, struct NetAddress to, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place) {
    return net_is_v4(to) ? try_send(net_v4_number(from), net_v4_number(to), protocol, packet, length, checksum_place)
        : ip6_try_send(from, to, protocol, packet, length, checksum_place);
}

static bool (*stop_function)();
static bool is_stopped; // the function may only say it once

void net_set_stop(bool (*should_stop)()) {
    stop_function = should_stop;
    is_stopped = false;
}

bool net_is_stopped() {
    if (stop_function != NULL && !is_stopped) {
        is_stopped = stop_function();
    }
    return is_stopped;
}
