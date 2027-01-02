#pragma once

#include "net_address.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What the firewall does, and how that is written for people. Programs use this too: the same
// structs are in programs/lib/firewall.h.

#define FIREWALL_TCP 1
#define FIREWALL_UDP 2
#define FIREWALL_BOTH (FIREWALL_TCP | FIREWALL_UDP)

enum FirewallKind {
    FIREWALL_ALLOW = 1, // others may come in
    FIREWALL_BLOCK = 2, // programs here can't go there
};

struct FirewallRule {
    uint8_t kind;
    uint8_t protocols; // of these
    uint8_t bits; // how many of the address must be the same, 0 for any address. IPv4 starts at 96.
    uint8_t unused;
    uint16_t first_port; // ours for what comes in, and theirs for what goes out
    uint16_t last_port;
    struct NetAddress address; // the other computer or network
};

#define FIREWALL_MOST_RULES 32

struct Firewall {
    uint32_t is_on;
    uint32_t answers_ping; // when it is on
    uint32_t num_rules;
    struct FirewallRule rules[FIREWALL_MOST_RULES];
};

// A rule is written like one of these. Without ports it is for all of them, and without tcp or
// udp it is for both.
//
//   allow tcp 22
//   allow udp 5000-5010 from 192.168.1.0/24
//   allow from 192.168.1.5
//   block tcp 25
//   block to 203.0.113.0/24
#define FIREWALL_TEXT_SIZE 96

bool firewall_read_rule(const char* text, struct FirewallRule* rule); // false if it isn't one
void firewall_write_rule(const struct FirewallRule* rule, char text[FIREWALL_TEXT_SIZE]);

bool firewall_is_good_rule(const struct FirewallRule* rule);
bool firewall_is_same_rule(const struct FirewallRule* a, const struct FirewallRule* b);
