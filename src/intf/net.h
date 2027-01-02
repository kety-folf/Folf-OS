#pragma once

#include "net_address.h"
#include "network_card.h"

#include <stdbool.h>
#include <stdint.h>

#define UDP_MAX_DATA 1472
#define UDP_MAX_DATA_IP6 1452
#define UDP_HEADER_SIZE 8
#define PROTOCOL_TCP 6
#define PROTOCOL_UDP 17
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
    NET_WAITING, // only from net_try_send
    NET_BLOCKED, // by our firewall
};

// What IPv4 uses, where addresses are numbers: 192.168.1.2 is 0xC0A80102, and 0 is not set.
// IPv6 has its own in ip6.h.
struct NetSettings {
    uint32_t address;
    uint32_t mask;
    uint32_t gateway;
    uint32_t name_server;
    uint32_t other_name_server; // if that one doesn't answer
    uint64_t renew_at; // times from timer_ms()
    uint64_t expires_at;
};

extern struct NetSettings net_settings; // used now

// All name servers to ask, the best first. Returns how many there are.
#define NET_MOST_NAME_SERVERS 4
int net_name_servers(struct NetAddress servers[NET_MOST_NAME_SERVERS]);

// What someone has chosen (see network_setup.h)
#define NET_COMPUTER_NAME_SIZE 16

enum Ip6Mode {
    IP6_AUTOMATIC,
    IP6_OFF,
    IP6_MANUAL,
};

struct NetSetup {
    uint32_t is_manual; // and otherwise the network says what to use
    uint32_t address; // these three only if it is manual
    uint32_t mask;
    uint32_t gateway;
    char computer_name[NET_COMPUTER_NAME_SIZE]; // what the router shows
    struct NetAddress name_servers[2]; // instead of those of the network, if the first isn't none
    uint32_t ip6_mode;
    uint32_t ip6_bits; // these three only if it is manual. So many are the same in the network.
    struct NetAddress ip6_address;
    struct NetAddress ip6_router; // or none
};

extern struct NetSetup net_setup;

// Use this from now on. What is open at the old address ends.
void net_change_setup(const struct NetSetup* setup);

const char* net_error(enum NetResult result);

// Start with a network card, or NULL if there isn't one yet.
void net_init(struct NetworkCard* card);
struct NetworkCard* net_card(); // the one that is used, or NULL

// Cards with USB can come and go at any time.
bool net_add_card(struct NetworkCard* card); // false if there are too many
void net_forget_card(struct NetworkCard* card);

// Deal with packets that have arrived. Call this often.
void net_poll();

// Get an address from the network if we don't have one yet.
enum NetResult net_connect();
bool net_is_connected(); // no need to call it now

// Get ready to send something there, which can need less than net_connect().
enum NetResult net_prepare(struct NetAddress address);

bool net_is_prepared(struct NetAddress address);

// Wait a moment if it isn't clear yet whether there is IPv6.
void net_wait_for_ip6();

// Turn "8.8.8.8" or "github.com" into addresses, to be tried in this order: a computer can
// have one for IPv6 and one for IPv4. Call net_connect() first.
#define NET_MOST_ADDRESSES 2
#define NET_HURRY 3000 // how long to try one if there is another (ms)
enum NetResult net_find_addresses(const char* name, struct NetAddress addresses[NET_MOST_ADDRESSES], int* count);
enum NetResult net_find_address(const char* name, struct NetAddress* address); // only the best one

// Connecting to the first one didn't work. Returns if it makes sense to try the next one.
bool net_should_try_next(struct NetAddress address, enum NetResult problem);

// Send one ping and wait for the answer.
enum NetResult net_ping(struct NetAddress address, uint16_t number, uint32_t* time_ms);

// Send a packet of another protocol. A checksum that also covers the addresses
// is filled in at checksum_place.
enum NetResult net_send(struct NetAddress address, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place);

// The same without waiting: NET_WAITING means to try again later.
enum NetResult net_try_send(struct NetAddress from, struct NetAddress to, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place);

// The address that another computer sees when we send something there.
struct NetAddress net_our_address(struct NetAddress address);
bool net_is_here(struct NetAddress address); // is it this computer?

// How much fits in one packet, with the TCP or UDP header.
uint32_t net_most_data(struct NetAddress address);

// UDP, for one conversation at a time: open a port, send, wait, then close.
// Only packets from their_port, and from their_address unless it is none, are
// accepted.
void udp_open(uint16_t our_port, struct NetAddress their_address, uint16_t their_port);
void udp_close();
enum NetResult udp_send(struct NetAddress address, const uint8_t* data, uint32_t length);

// Wait for a packet until a time from timer_ms().
enum NetResult udp_receive(uint64_t until, uint8_t data[UDP_MAX_DATA], uint32_t* length);

// Until this is called with NULL, waiting ends with NET_STOPPED once should_stop
// returns true. Call net_is_stopped() in every loop that waits for long.
void net_set_stop(bool (*should_stop)());
bool net_is_stopped();

// A number that is hard for others on the network to guess.
uint32_t net_random();
