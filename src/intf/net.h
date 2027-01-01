#pragma once

#include "network_card.h"

#include <stdbool.h>
#include <stdint.h>

#define UDP_MAX_DATA 1472
#define PROTOCOL_TCP 6
#define IP_BROADCAST 0xFFFFFFFF

enum NetResult {
    NET_OK,
    NET_NO_CARD,
    NET_NO_CABLE,
    NET_NO_ADDRESS,
    NET_NO_NAME_SERVER,
    NET_BAD_NAME,
    NET_NAME_NOT_FOUND,
    NET_UNREACHABLE,
    NET_TIMEOUT,
    NET_SEND_FAILED,
    NET_REFUSED,
    NET_CLOSED,
    NET_STOPPED,
    NET_NOT_SECURE,
};

// Addresses are numbers: 192.168.1.2 is 0xC0A80102. 0 means not set.
struct NetSettings {
    uint32_t address;
    uint32_t mask;
    uint32_t gateway;
    uint32_t name_server;
    uint64_t renew_at; // times from timer_ms()
    uint64_t expires_at;
};

extern struct NetSettings net_settings;

const char* net_error(enum NetResult result);

// Use a network card, or NULL if there isn't one.
void net_init(struct NetworkCard* card);
struct NetworkCard* net_card();

// Deal with packets that have arrived. Call this often.
void net_poll();

// Get an address from the network if we don't have one yet.
enum NetResult net_connect();

// Turn "8.8.8.8" or "github.com" into an address. Call net_connect() first.
enum NetResult net_find_address(const char* name, uint32_t* address);

// Send one ping and wait for the answer.
enum NetResult net_ping(uint32_t address, uint16_t number, uint32_t* time_ms);

// Send a packet of another protocol. A checksum that also covers the addresses
// is filled in at checksum_place.
enum NetResult net_send(uint32_t address, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place);

// UDP, for one conversation at a time: open a port, send, wait, then close.
// Only packets from their_port, and from their_address unless it is 0, are
// accepted.
void udp_open(uint16_t our_port, uint32_t their_address, uint16_t their_port);
void udp_close();
enum NetResult udp_send(uint32_t address, const uint8_t* data, uint32_t length);

// Wait for a packet until a time from timer_ms().
enum NetResult udp_receive(uint64_t until, uint8_t data[UDP_MAX_DATA], uint32_t* length);

// Until this is called with NULL, waiting ends with NET_STOPPED once should_stop
// returns true. Call net_is_stopped() in every loop that waits for long.
void net_set_stop(bool (*should_stop)());
bool net_is_stopped();

// A number that is hard for others on the network to guess.
uint32_t net_random();
