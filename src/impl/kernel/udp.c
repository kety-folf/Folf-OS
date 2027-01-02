#include "udp.h"
#include "bytes.h"
#include "firewall.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

#define DHCP_OURS 68
#define DHCP_THEIRS 67

static struct UdpPort* ports = NULL;
static struct UdpPort one; // for the simple functions in net.h
static bool is_one_open = false;

static bool is_used(uint16_t number, uint8_t families) {
    for (const struct UdpPort* port = ports; port != NULL; port = port->next) {
        if (port->our_port == number && (port->families & families)) {
            return true;
        }
    }

    return false;
}

void udp_init() {
    ports = NULL;
    is_one_open = false;
}

bool udp_port_open(struct UdpPort* port) {
    if (port->our_port != 0 && is_used(port->our_port, port->families)) {
        return false;
    }
    while (port->our_port == 0 || is_used(port->our_port, NET_BOTH)) {
        port->our_port = 49152 + net_random() % 16384;
    }
    port->start = 0;
    port->count = 0;
    port->next = ports;
    ports = port;
    return true;
}

void udp_port_close(struct UdpPort* port) {
    for (struct UdpPort** place = &ports; *place != NULL; place = &(*place)->next) {
        if (*place == port) {
            *place = port->next;
            return;
        }
    }
}

const struct UdpPacket* udp_port_first(const struct UdpPort* port) {
    return port->count > 0 ? &port->packets[port->start] : NULL;
}

void udp_port_next(struct UdpPort* port) {
    if (port->count > 0) {
        port->start = (port->start + 1) % UDP_QUEUE_SIZE;
        port->count--;
    }
}

enum NetResult udp_port_send(const struct UdpPort* port, struct NetAddress address, uint16_t their_port, const uint8_t* data, uint32_t length) {
    uint8_t packet[UDP_HEADER_SIZE + UDP_MAX_DATA];

    if (length > UDP_MAX_DATA) {
        return NET_SEND_FAILED;
    }
    // without an address, nothing else would work
    if (!firewall_lets_out(FIREWALL_UDP, address, their_port) && (port->our_port != DHCP_OURS || their_port != DHCP_THEIRS)) {
        firewall_was_blocked(true, FIREWALL_UDP, address, their_port);
        return NET_BLOCKED;
    }
    firewall_expect_answer(address, their_port, port->our_port);

    set16(packet, port->our_port);
    set16(packet + 2, their_port);
    set16(packet + 4, UDP_HEADER_SIZE + length);
    memcpy(packet + UDP_HEADER_SIZE, data, length);
    return net_send(address, PROTOCOL_UDP, packet, UDP_HEADER_SIZE + length, 6);
}

// The length and checksum are right already.
void udp_packet(struct NetAddress from, struct NetAddress to, const uint8_t* packet, uint32_t length) {
    uint16_t from_port = get16(packet);

    for (struct UdpPort* port = ports; port != NULL; port = port->next) {
        if (port->our_port != get16(packet + 2) || !(port->families & net_kind(to))
            || (!net_is_none(port->our_address) && !net_is_same(port->our_address, to)) || (port->their_port != 0 && port->their_port != from_port)
            || (!net_is_none(port->their_address) && !net_is_same(port->their_address, from))) {
            continue;
        }
        if (!firewall_lets_in(FIREWALL_UDP, from, from_port, port->our_port)) {
            firewall_was_blocked(false, FIREWALL_UDP, from, port->our_port);
            return;
        }

        // There is room for a few, so that a fake answer can't push out the real one.
        if (port->count < UDP_QUEUE_SIZE) {
            struct UdpPacket* place = &port->packets[(port->start + port->count++) % UDP_QUEUE_SIZE];

            port->arrived++;
            place->from = from;
            place->from_port = from_port;
            place->length = length - UDP_HEADER_SIZE;
            memcpy(place->data, packet + UDP_HEADER_SIZE, place->length);
        }
        return;
    }
}

// ---- One conversation at a time ----

void udp_open(uint16_t our_port, struct NetAddress their_address, uint16_t their_port) {
    udp_close();
    one.families = NET_BOTH;
    one.our_port = our_port;
    one.their_address = their_address;
    one.their_port = their_port;
    if (!udp_port_open(&one)) {
        one.our_port = 0; // another program has it, so take any
        udp_port_open(&one);
    }
    is_one_open = true;
}

void udp_close() {
    if (is_one_open) {
        udp_port_close(&one);
        is_one_open = false;
    }
}

enum NetResult udp_send(struct NetAddress address, const uint8_t* data, uint32_t length) {
    return udp_port_send(&one, address, one.their_port, data, length);
}

enum NetResult udp_receive(uint64_t until, uint8_t data[UDP_MAX_DATA], uint32_t* length) {
    while (true) {
        net_poll();

        const struct UdpPacket* packet = udp_port_first(&one);
        if (packet != NULL) {
            *length = packet->length;
            memcpy(data, packet->data, packet->length);
            udp_port_next(&one);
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
