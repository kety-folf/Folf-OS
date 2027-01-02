#pragma once

#include "net.h"

#include <stdint.h>

// The system calls for the Network page of Settings. Programs have these structs too (see
// programs/lib/network.h). New things can only be added at the end.

struct NetworkDetails {
    char card[48]; // empty if there is none
    uint8_t number[8]; // the first 6 are its MAC address
    uint32_t has_cable;
    uint32_t may_change; // only admins can
    uint32_t address; // used now, or 0
    uint32_t mask;
    uint32_t gateway;
    uint32_t num_cards;
    struct NetAddress name_servers[NET_MOST_NAME_SERVERS];
    struct NetAddress ip6_address; // these are none if there is none
    struct NetAddress ip6_local; // only for this network
    struct NetAddress ip6_router;
    uint32_t ip6_bits;
    uint32_t is_ip6_taken; // another computer has the chosen address
    struct NetSetup setup;
};

int64_t network_call_get(uint64_t address, uint64_t size); // 0 or a problem

// Returns 0, a problem, or a SetupProblem above 0.
int64_t network_call_change(uint64_t address, uint64_t size);

// Get an address from the network, or wait for the cable. 0 or a problem
int64_t network_call_connect();
