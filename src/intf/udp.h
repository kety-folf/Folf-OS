#pragma once

#include "net.h"

#include <stdbool.h>
#include <stdint.h>

// UDP: single packets, which can get lost. Each port that is open keeps what arrives
// until it is read.

#define UDP_QUEUE_SIZE 8

struct UdpPacket {
    struct NetAddress from;
    uint16_t from_port;
    uint32_t length;
    uint8_t data[UDP_MAX_DATA];
};

struct UdpPort {
    struct UdpPort* next;
    uint16_t our_port;
    uint8_t families; // NET_IP4, NET_IP6 or both
    struct NetAddress our_address; // 127.0.0.1 if only programs here may send to it, or none
    struct NetAddress their_address; // only accept packets from here, or none
    uint16_t their_port; // the same, or 0
    uint32_t start; // of the queue
    uint32_t count;
    uint32_t arrived; // ever
    struct UdpPacket packets[UDP_QUEUE_SIZE];
};

// Start using a port, with the addresses already filled in. our_port is 0 for any.
// False if it is used already.
bool udp_port_open(struct UdpPort* port);
void udp_port_close(struct UdpPort* port);

const struct UdpPacket* udp_port_first(const struct UdpPort* port); // NULL if there is none
void udp_port_next(struct UdpPort* port); // throw the first one away

// This may wait to find out where the other computer is.
enum NetResult udp_port_send(const struct UdpPort* port, struct NetAddress address, uint16_t their_port, const uint8_t* data, uint32_t length);

// ---- Only for net.c ----

void udp_init();
void udp_packet(struct NetAddress from, struct NetAddress to, const uint8_t* packet, uint32_t length);
