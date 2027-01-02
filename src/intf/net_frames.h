#pragma once

#include "net.h"

// What net.c (IPv4) and ip6.c (IPv6) share. Nothing else needs this.

// A packet is an Ethernet header, then an IP header, then the data.
#define ETHERNET_SIZE 14
#define TYPE_IP 0x0800
#define TYPE_ARP 0x0806
#define TYPE_IP6 0x86DD

extern uint8_t net_frame[FRAME_SIZE]; // the packet being sent

// Send what is in net_frame, after adding the Ethernet header.
bool net_send_frame(const uint8_t to[6], uint16_t type, uint32_t data_length);

// Give the IP packet in net_frame to this computer itself.
void net_loop_frame(uint32_t length);

uint32_t net_add_to_sum(uint32_t sum, const uint8_t* data, uint32_t length);
uint16_t net_finish_sum(uint32_t sum);

// Find the card address of a computer on our own network, asking for it if needed. Returns
// NET_WAITING if it hasn't answered yet.
enum NetResult net_look_for_neighbour(struct NetAddress address, bool (*ask)(struct NetAddress address), uint8_t mac[6]);
void net_neighbour_answered(struct NetAddress address, const uint8_t mac[6]);

// An answer to a ping, or why there is none
void net_ping_answered(struct NetAddress address, uint16_t id, uint16_t number, enum NetResult result);
