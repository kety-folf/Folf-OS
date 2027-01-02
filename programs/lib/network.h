#pragma once

#include "folf.h"

// The network settings of the computer. This needs Folf-OS 2.9 or newer. In IPv4, an
// address like 192.168.1.2 is 0xC0A80102, and 0 is none.

#define NETWORK_NAME_SIZE 16
#define NETWORK_ADDRESS_SIZE 16 // as a text

// Any address. IPv4 is in it as ::ffff:192.168.1.2, and all zeros is none.
struct NetAddress {
    uint8_t bytes[16];
};
#define NET_ADDRESS_TEXT_SIZE 46

// These are in src/impl/kernel/net_address.c.
struct NetAddress net_v4(uint32_t number);
bool net_is_v4(struct NetAddress address);
bool net_is_none(struct NetAddress address);
bool net_read_address(const char* text, struct NetAddress* address);
void net_write_address(struct NetAddress address, char text[NET_ADDRESS_TEXT_SIZE]);

// Who is on the other side of a connection? connection_who in connect.h only knows IPv4. All
// zeros if it is a program on this computer. False if it isn't connected.
struct NetworkOther {
    struct NetAddress address;
    uint32_t port;
};
bool network_who(int64_t connection, struct NetworkOther* other);

enum Ip6Mode {
    IP6_AUTOMATIC,
    IP6_OFF,
    IP6_MANUAL,
};

// What someone has chosen. The kernel has the same structs (see src/intf/net.h and network_call.h).
struct NetworkSetup {
    uint32_t is_manual; // and otherwise the network says what to use (DHCP)
    uint32_t address; // these three only if it is manual
    uint32_t mask;
    uint32_t router;
    char computer_name[NETWORK_NAME_SIZE];
    struct NetAddress dns[2]; // instead of those of the network, if the first isn't none
    uint32_t ip6_mode;
    uint32_t ip6_bits; // these three only if it is manual
    struct NetAddress ip6_address;
    struct NetAddress ip6_router; // or none
};

struct NetworkDetails {
    char card[48]; // empty if there is none
    uint8_t number[8]; // the first 6 are its MAC address
    uint32_t has_cable;
    uint32_t may_change; // only admins can
    uint32_t address; // used now, or 0
    uint32_t mask;
    uint32_t router;
    uint32_t num_cards;
    struct NetAddress dns[4];
    struct NetAddress ip6_address; // these are none if there is none
    struct NetAddress ip6_local; // only for this network
    struct NetAddress ip6_router;
    uint32_t ip6_bits;
    uint32_t is_ip6_taken; // another computer has the chosen address
    struct NetworkSetup setup;
};

bool network_details(struct NetworkDetails* details); // false if this Folf-OS is too old

// Use this from now on, for everyone. NULL if that worked, and otherwise what is wrong.
const char* network_change(const struct NetworkSetup* setup);

// Get an address if there is none. This can take some seconds. NULL if that worked.
const char* network_connect();

void network_write_address(uint32_t address, char text[NETWORK_ADDRESS_SIZE]); // 0 is empty
bool network_read_address(const char* text, uint32_t* address);

// The IPv6 part of a setup as a text: empty for automatic, "off", or like 2001:db8::5/64
#define NETWORK_IP6_TEXT_SIZE (NET_ADDRESS_TEXT_SIZE + 4)
void network_write_ip6(const struct NetworkSetup* setup, char text[NETWORK_IP6_TEXT_SIZE]);
bool network_read_ip6(const char* text, struct NetworkSetup* setup);
