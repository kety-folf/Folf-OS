#pragma once

#include "net.h"

#include <stdbool.h>
#include <stdint.h>

// IPv6. The computer makes its own addresses here: one that only works in its own network
// (fe80::...), and one for each network that the router tells us about. Nothing happens if
// there is no router that knows IPv6, so a network without it isn't slower.
//
// Programs use net.h, which does both kinds.

void ip6_start(); // once there is a card with a cable. Does nothing if it has started already.
void ip6_stop(); // forget everything
void ip6_work(); // call this often
bool ip6_is_settling(); // is it worth waiting a moment for an address?

bool ip6_has_address(); // one that also works in other networks
bool ip6_has_router();
bool ip6_is_ours(struct NetAddress address);
bool ip6_can_reach(struct NetAddress address);
bool ip6_is_good_for(struct NetAddress address); // or would IPv4 be better?

// The address we would use to send something there, or none.
struct NetAddress ip6_our_address(struct NetAddress to);

// As net_try_send
enum NetResult ip6_try_send(struct NetAddress from, struct NetAddress to, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t checksum_place);
uint32_t ip6_most_data(struct NetAddress to); // in one packet, with its TCP or UDP header

// from_mac is NULL if it comes from this computer.
void ip6_receive(const uint8_t* from_mac, const uint8_t* packet, uint32_t space);

struct Ip6Details {
    struct NetAddress local; // fe80::...
    struct NetAddress address; // the one for other networks
    uint32_t bits; // of it that are the same in the whole network
    struct NetAddress router;
    struct NetAddress name_servers[2];
    bool is_taken; // another computer has the address that someone chose
};
void ip6_get_details(struct Ip6Details* details); // what there isn't is none
