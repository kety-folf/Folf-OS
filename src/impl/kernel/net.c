#include "net.h"
#include "bytes.h"
#include "dhcp.h"
#include "dns.h"
#include "string.h"
#include "tcp.h"
#include "timer.h"

#include <stddef.h>

// A packet is an Ethernet header, then an IP header, then the data.
#define ETHERNET_SIZE 14
#define IP_SIZE 20
#define ICMP_SIZE 8
#define UDP_SIZE 8
#define ARP_SIZE 28
#define MIN_FRAME_SIZE 60

#define TYPE_IP 0x0800
#define TYPE_ARP 0x0806
#define PROTOCOL_ICMP 1
#define PROTOCOL_UDP 17

#define ARP_REQUEST 1
#define ARP_REPLY 2
#define ICMP_ECHO_REPLY 0
#define ICMP_UNREACHABLE 3
#define ICMP_ECHO_REQUEST 8
#define ICMP_TIME_EXCEEDED 11

#define MAX_PACKETS_PER_POLL 64
#define PING_TIMEOUT 2000
#define ARP_TIMEOUT 1000
#define ARP_TRIES 3
#define ARP_KEEP_TIME (60 * 1000)
#define NUM_NEIGHBOURS 16
#define UDP_QUEUE_SIZE 8

struct NetSettings net_settings;

static struct NetworkCard* current_card = NULL;
static uint8_t received[RECEIVE_SIZE];
static uint8_t frame[FRAME_SIZE]; // the packet being sent
static uint16_t next_packet_id = 0;

static const uint8_t broadcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

// Computers on our own network whose card addresses we know.
struct Neighbour {
    uint32_t address;
    uint8_t mac[6];
    uint64_t expires_at;
};
static struct Neighbour neighbours[NUM_NEIGHBOURS];
static uint32_t wanted_neighbour = 0;

// The ping we are waiting for.
static struct {
    bool is_waiting;
    enum NetResult result;
    uint32_t address;
    uint16_t id;
    uint16_t number;
} ping;

// The open UDP port and the packets that arrived for it, oldest first. There is
// room for a few, so that a fake answer can't push out the real one.
static struct {
    uint16_t our_port; // 0 if closed
    uint32_t their_address;
    uint16_t their_port;
    uint32_t count;
    struct {
        uint32_t length;
        uint8_t data[UDP_MAX_DATA];
    } packets[UDP_QUEUE_SIZE];
} udp;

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

static uint32_t add_to_sum(uint32_t sum, const uint8_t* data, uint32_t length) {
    for (uint32_t i = 0; i + 1 < length; i += 2) {
        sum += get16(data + i);
    }
    if (length % 2 == 1) {
        sum += data[length - 1] << 8;
    }

    return sum;
}

static uint16_t finish_sum(uint32_t sum) {
    while (sum > 0xFFFF) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }

    return ~sum;
}

// UDP and TCP checksums also cover the addresses.
static uint16_t full_checksum(uint8_t protocol, uint32_t from, uint32_t to, const uint8_t* packet, uint32_t length) {
    uint32_t sum = protocol + length;

    sum += (from >> 16) + (from & 0xFFFF) + (to >> 16) + (to & 0xFFFF);
    return finish_sum(add_to_sum(sum, packet, length));
}

// ---- Sending ----

// Send what is in frame, after adding the Ethernet header.
static bool send_frame(const uint8_t to[6], uint16_t type, uint32_t data_length) {
    uint32_t length = ETHERNET_SIZE + data_length;

    memcpy(frame, to, 6);
    memcpy(frame + 6, current_card->mac, 6);
    set16(frame + 12, type);

    if (length < MIN_FRAME_SIZE) {
        memset(frame + length, 0, MIN_FRAME_SIZE - length);
        length = MIN_FRAME_SIZE;
    }

    return current_card->send(frame, length);
}

// Send the data already placed in frame after the space for the IP header.
static bool send_ip(const uint8_t to_mac[6], uint32_t to, uint8_t protocol, uint32_t data_length) {
    uint8_t* ip = frame + ETHERNET_SIZE;

    memset(ip, 0, IP_SIZE);
    ip[0] = 0x45; // version 4, 5 * 4 byte header
    set16(ip + 2, IP_SIZE + data_length);
    set16(ip + 4, next_packet_id++);
    set16(ip + 6, 0x4000); // don't split into pieces
    ip[8] = 64; // how many routers it can go through
    ip[9] = protocol;
    set32(ip + 12, net_settings.address);
    set32(ip + 16, to);
    set16(ip + 10, finish_sum(add_to_sum(0, ip, IP_SIZE)));

    return send_frame(to_mac, TYPE_IP, IP_SIZE + data_length);
}

static bool send_arp(uint16_t operation, const uint8_t to_mac[6], const uint8_t target_mac[6], uint32_t target) {
    uint8_t* arp = frame + ETHERNET_SIZE;

    set16(arp, 1); // Ethernet
    set16(arp + 2, TYPE_IP);
    arp[4] = 6; // address sizes
    arp[5] = 4;
    set16(arp + 6, operation);
    memcpy(arp + 8, current_card->mac, 6);
    set32(arp + 14, net_settings.address);
    memcpy(arp + 18, target_mac, 6);
    set32(arp + 24, target);

    return send_frame(to_mac, TYPE_ARP, ARP_SIZE);
}

// ---- Neighbours ----

static struct Neighbour* find_neighbour(uint32_t address) {
    for (int i = 0; i < NUM_NEIGHBOURS; i++) {
        if (neighbours[i].address == address && timer_ms() < neighbours[i].expires_at) {
            return &neighbours[i];
        }
    }

    return NULL;
}

static void remember_neighbour(uint32_t address, const uint8_t mac[6]) {
    struct Neighbour* place = &neighbours[0];

    // use its old place, or else the one that expires first
    for (int i = 0; i < NUM_NEIGHBOURS; i++) {
        if (neighbours[i].address == address) {
            place = &neighbours[i];
            break;
        }
        if (neighbours[i].expires_at < place->expires_at) {
            place = &neighbours[i];
        }
    }

    place->address = address;
    memcpy(place->mac, mac, 6);
    place->expires_at = timer_ms() + ARP_KEEP_TIME;
}

// Find which card address to send a packet to, asking the network if needed.
static enum NetResult find_mac(uint32_t address, uint8_t mac[6]) {
    if (address == IP_BROADCAST) {
        memcpy(mac, broadcast_mac, 6);
        return NET_OK;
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

    for (int i = 0; i < ARP_TRIES; i++) {
        static const uint8_t unknown_mac[6] = { 0 };
        uint64_t start = timer_ms();
        struct Neighbour* neighbour = find_neighbour(address);

        if (neighbour == NULL && !send_arp(ARP_REQUEST, broadcast_mac, unknown_mac, address)) {
            return NET_SEND_FAILED;
        }

        wanted_neighbour = address;
        while (neighbour == NULL && timer_ms() - start < ARP_TIMEOUT) {
            timer_rest();
            net_poll();
            neighbour = find_neighbour(address);
        }
        wanted_neighbour = 0;

        if (neighbour != NULL) {
            memcpy(mac, neighbour->mac, 6);
            return NET_OK;
        }
    }

    return NET_UNREACHABLE;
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
    } else if (operation == ARP_REPLY && sender == wanted_neighbour) {
        // only believe answers to questions we asked
        remember_neighbour(sender, sender_mac);
    }
}

static void receive_icmp(const uint8_t* from_mac, uint32_t from, uint32_t to, const uint8_t* icmp, uint32_t length) {
    if (length < ICMP_SIZE || finish_sum(add_to_sum(0, icmp, length)) != 0) {
        return;
    }

    if (icmp[0] == ICMP_ECHO_REQUEST && icmp[1] == 0) {
        // answer pings sent to us, but not to everyone
        if (net_settings.address == 0 || to != net_settings.address || length > FRAME_SIZE - ETHERNET_SIZE - IP_SIZE) {
            return;
        }

        uint8_t* reply = frame + ETHERNET_SIZE + IP_SIZE;
        memcpy(reply, icmp, length);
        reply[0] = ICMP_ECHO_REPLY;
        set16(reply + 2, 0);
        set16(reply + 2, finish_sum(add_to_sum(0, reply, length)));
        send_ip(from_mac, from, PROTOCOL_ICMP, length);
        return;
    }

    if (!ping.is_waiting) {
        return;
    }

    if (icmp[0] == ICMP_ECHO_REPLY) {
        if (from == ping.address && get16(icmp + 4) == ping.id && get16(icmp + 6) == ping.number) {
            ping.is_waiting = false;
            ping.result = NET_OK;
        }
    } else if (icmp[0] == ICMP_UNREACHABLE || icmp[0] == ICMP_TIME_EXCEEDED) {
        // errors include the start of the packet that caused them
        const uint8_t* ip = icmp + ICMP_SIZE;
        uint32_t left = length - ICMP_SIZE;
        uint32_t header = left > 0 ? (ip[0] & 0x0F) * 4 : 0;

        if (header < IP_SIZE || left < header + ICMP_SIZE || ip[9] != PROTOCOL_ICMP || get32(ip + 16) != ping.address) {
            return;
        }
        if (get16(ip + header + 4) == ping.id && get16(ip + header + 6) == ping.number) {
            ping.is_waiting = false;
            ping.result = NET_UNREACHABLE;
        }
    }
}

static void receive_udp(uint32_t from, uint32_t to, const uint8_t* packet, uint32_t space) {
    if (space < UDP_SIZE) {
        return;
    }

    uint32_t length = get16(packet + 4);
    if (length < UDP_SIZE || length > space || length - UDP_SIZE > UDP_MAX_DATA) {
        return;
    }

    // a checksum of 0 means it wasn't used
    if (get16(packet + 6) != 0 && full_checksum(PROTOCOL_UDP, from, to, packet, length) != 0) {
        return;
    }

    if (udp.our_port == 0 || get16(packet + 2) != udp.our_port || get16(packet) != udp.their_port) {
        return;
    }
    if ((udp.their_address != 0 && from != udp.their_address) || udp.count == UDP_QUEUE_SIZE) {
        return;
    }

    udp.packets[udp.count].length = length - UDP_SIZE;
    memcpy(udp.packets[udp.count].data, packet + UDP_SIZE, length - UDP_SIZE);
    udp.count++;
}

static void receive_ip(const uint8_t* from_mac, const uint8_t* ip, uint32_t space) {
    if (space < IP_SIZE || ip[0] >> 4 != 4) {
        return;
    }

    uint32_t header = (ip[0] & 0x0F) * 4;
    uint32_t length = get16(ip + 2);
    if (header < IP_SIZE || length < header || length > space || finish_sum(add_to_sum(0, ip, header)) != 0) {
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
    if (net_settings.address != 0 && to != net_settings.address && to != IP_BROADCAST && to != network_broadcast) {
        return;
    }

    if (ip[9] == PROTOCOL_ICMP) {
        receive_icmp(from_mac, from, to, ip + header, length - header);
    } else if (ip[9] == PROTOCOL_UDP) {
        receive_udp(from, to, ip + header, length - header);
    } else if (ip[9] == PROTOCOL_TCP) {
        if (full_checksum(PROTOCOL_TCP, from, to, ip + header, length - header) == 0) {
            tcp_packet(from, ip + header, length - header);
        }
    }
}

void net_poll() {
    if (current_card == NULL) {
        return;
    }

    // stop using an address that is no longer ours
    if (net_settings.address != 0 && timer_ms() >= net_settings.expires_at) {
        memset(&net_settings, 0, sizeof(net_settings));
    }

    for (int i = 0; i < MAX_PACKETS_PER_POLL; i++) {
        uint32_t length = current_card->receive(received);

        if (length == 0) {
            return;
        }
        if (length < ETHERNET_SIZE) {
            continue;
        }
        if (memcmp(received, current_card->mac, 6) != 0 && memcmp(received, broadcast_mac, 6) != 0) {
            continue;
        }

        uint16_t type = get16(received + 12);
        if (type == TYPE_ARP) {
            receive_arp(received + ETHERNET_SIZE, length - ETHERNET_SIZE);
        } else if (type == TYPE_IP) {
            receive_ip(received + 6, received + ETHERNET_SIZE, length - ETHERNET_SIZE);
        }
    }
}

// ---- Things to use ----

void net_init(struct NetworkCard* card) {
    current_card = card;
    memset(&net_settings, 0, sizeof(net_settings));
    memset(neighbours, 0, sizeof(neighbours));
    memset(&ping, 0, sizeof(ping));
    memset(&udp, 0, sizeof(udp));
}

struct NetworkCard* net_card() {
    return current_card;
}

enum NetResult net_connect() {
    if (current_card == NULL) {
        return NET_NO_CARD;
    }

    // a card needs a few seconds after starting
    uint64_t start = timer_ms();
    while (!current_card->has_link()) {
        if (timer_ms() - start > 4000) {
            return NET_NO_CABLE;
        }
        timer_rest();
    }

    net_poll();
    if (net_settings.address != 0 && timer_ms() < net_settings.renew_at) {
        return NET_OK;
    }

    // if renewing fails, the old address can be used until it expires
    struct NetSettings old = net_settings;
    memset(&net_settings, 0, sizeof(net_settings));
    enum NetResult result = dhcp_get_address(current_card->mac);
    if (result != NET_OK && old.address != 0 && timer_ms() < old.expires_at) {
        net_settings = old;
        return NET_OK;
    }

    return result;
}

// "192.168.1.2" -> 0xC0A80102
static bool read_address(const char* text, uint32_t* address) {
    uint32_t value = 0;

    for (int i = 0; i < 4; i++) {
        uint32_t part = 0;
        int digits = 0;

        while (*text >= '0' && *text <= '9' && digits < 3) {
            part = part * 10 + (*text++ - '0');
            digits++;
        }
        if (digits == 0 || part > 255 || *text != (i < 3 ? '.' : '\0')) {
            return false;
        }
        text++;
        value = value << 8 | part;
    }

    *address = value;
    return true;
}

enum NetResult net_find_address(const char* name, uint32_t* address) {
    return read_address(name, address) ? NET_OK : dns_find(name, address);
}

enum NetResult net_ping(uint32_t address, uint16_t number, uint32_t* time_ms) {
    uint8_t mac[6];
    uint8_t* icmp = frame + ETHERNET_SIZE + IP_SIZE;
    uint32_t length = ICMP_SIZE + 32;

    // a network doesn't send our own packets back to us
    if (address != 0 && address == net_settings.address) {
        *time_ms = 0;
        return NET_OK;
    }

    enum NetResult result = find_mac(address, mac);
    if (result != NET_OK) {
        return result;
    }

    ping.address = address;
    ping.id = net_random();
    ping.number = number;
    ping.result = NET_TIMEOUT;
    ping.is_waiting = true;

    memset(icmp, 0, length);
    icmp[0] = ICMP_ECHO_REQUEST;
    set16(icmp + 4, ping.id);
    set16(icmp + 6, number);
    for (uint32_t i = ICMP_SIZE; i < length; i++) {
        icmp[i] = 'a' + i % 26;
    }
    set16(icmp + 2, finish_sum(add_to_sum(0, icmp, length)));

    uint64_t start = timer_ms();
    if (!send_ip(mac, address, PROTOCOL_ICMP, length)) {
        ping.is_waiting = false;
        return NET_SEND_FAILED;
    }

    while (ping.is_waiting && timer_ms() - start < PING_TIMEOUT) {
        timer_rest();
        net_poll();
    }

    ping.is_waiting = false;
    *time_ms = timer_ms() - start;
    return ping.result;
}

enum NetResult net_send(uint32_t address, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place) {
    uint8_t mac[6];
    uint8_t* data = frame + ETHERNET_SIZE + IP_SIZE;

    if (length > FRAME_SIZE - ETHERNET_SIZE - IP_SIZE) {
        return NET_SEND_FAILED;
    }

    // this may use frame, so do it first
    enum NetResult result = find_mac(address, mac);
    if (result != NET_OK) {
        return result;
    }

    memcpy(data, packet, length);
    set16(data + checksum_place, 0);
    uint16_t checksum = full_checksum(protocol, net_settings.address, address, data, length);
    // for UDP, 0 would mean "no checksum"; 0xFFFF counts as the same number
    set16(data + checksum_place, checksum == 0 ? 0xFFFF : checksum);

    return send_ip(mac, address, protocol, length) ? NET_OK : NET_SEND_FAILED;
}

void udp_open(uint16_t our_port, uint32_t their_address, uint16_t their_port) {
    udp.our_port = our_port;
    udp.their_address = their_address;
    udp.their_port = their_port;
    udp.count = 0;
}

void udp_close() {
    udp.our_port = 0;
    udp.count = 0;
}

enum NetResult udp_send(uint32_t address, const uint8_t* data, uint32_t length) {
    uint8_t packet[UDP_SIZE + UDP_MAX_DATA];

    if (length > UDP_MAX_DATA) {
        return NET_SEND_FAILED;
    }

    set16(packet, udp.our_port);
    set16(packet + 2, udp.their_port);
    set16(packet + 4, UDP_SIZE + length);
    memcpy(packet + UDP_SIZE, data, length);
    return net_send(address, PROTOCOL_UDP, packet, UDP_SIZE + length, 6);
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

enum NetResult udp_receive(uint64_t until, uint8_t data[UDP_MAX_DATA], uint32_t* length) {
    while (1) {
        net_poll();

        if (udp.count > 0) {
            *length = udp.packets[0].length;
            memcpy(data, udp.packets[0].data, *length);

            udp.count--;
            for (uint32_t i = 0; i < udp.count; i++) {
                udp.packets[i] = udp.packets[i + 1];
            }
            return NET_OK;
        }

        if (timer_ms() >= until) {
            return NET_TIMEOUT;
        }
        if (net_is_stopped()) {
            return NET_STOPPED;
        }
        timer_rest();
    }
}
