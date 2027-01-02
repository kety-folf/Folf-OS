#pragma once

#include <stdbool.h>
#include <stdint.h>

// The address of a computer: IPv6, like fe80::1, or IPv4, like 192.168.1.2. The old ones
// are stored as ::ffff:192.168.1.2, which is how IPv6 writes them. All zeros is none.
struct NetAddress {
    uint8_t bytes[16];
};

#define NET_ADDRESS_TEXT_SIZE 46
#define NET_THIS_COMPUTER 0x7F000001 // 127.0.0.1

// For what can use one kind, or both
#define NET_IP4 1
#define NET_IP6 2
#define NET_BOTH (NET_IP4 | NET_IP6)
uint8_t net_kind(struct NetAddress address);

// IPv4 addresses are also numbers: 192.168.1.2 is 0xC0A80102. 0 means none.
struct NetAddress net_v4(uint32_t number);
uint32_t net_v4_number(struct NetAddress address); // 0 if it is IPv6

bool net_is_v4(struct NetAddress address);
bool net_is_none(struct NetAddress address);
bool net_is_same(struct NetAddress a, struct NetAddress b);
bool net_is_loop(struct NetAddress address); // 127.0.0.1 or ::1, which is always this computer
bool net_is_link_local(struct NetAddress address); // fe80::, which only works in its own network
bool net_is_multicast(struct NetAddress address); // ff00::, for several computers
struct NetAddress net_loop_address(); // ::1

// Do the first bits match?
bool net_is_in_network(struct NetAddress address, struct NetAddress network, uint32_t bits);

// IPv4 only, or both kinds. The one for both allows [::1] too, as in a web address.
bool net_read_v4(const char* text, uint32_t* number);
bool net_read_address(const char* text, struct NetAddress* address);
void net_write_address(struct NetAddress address, char text[NET_ADDRESS_TEXT_SIZE]);
