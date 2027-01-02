#pragma once

#include "network.h"

// The firewall of the computer. This needs Folf-OS 3.8 or newer. What the rules mean is explained
// in src/intf/firewall.h and firewall_text.h, which have the same structs.

#define FIREWALL_TCP 1
#define FIREWALL_UDP 2
#define FIREWALL_BOTH (FIREWALL_TCP | FIREWALL_UDP)

enum FirewallKind {
    FIREWALL_ALLOW = 1, // others may come in
    FIREWALL_BLOCK = 2, // programs here can't go there
};

struct FirewallRule {
    uint8_t kind;
    uint8_t protocols;
    uint8_t bits;
    uint8_t unused;
    uint16_t first_port;
    uint16_t last_port;
    struct NetAddress address;
};

#define FIREWALL_MOST_RULES 32

struct Firewall {
    uint32_t is_on;
    uint32_t answers_ping;
    uint32_t num_rules;
    struct FirewallRule rules[FIREWALL_MOST_RULES];
};

struct FirewallBlocked {
    struct NetAddress address;
    uint16_t port; // ours for what comes in, and theirs for what goes out
    uint8_t protocol;
    uint8_t is_outgoing;
    uint32_t count;
    uint32_t seconds; // ago
};
#define FIREWALL_MOST_BLOCKED 16

struct FirewallDetails {
    uint32_t may_change; // only admins can
    uint32_t num_blocked; // the last one is first
    struct FirewallBlocked blocked[FIREWALL_MOST_BLOCKED];
    struct Firewall firewall;
};

bool firewall_details(struct FirewallDetails* details); // false if this Folf-OS is too old
const char* firewall_change(const struct Firewall* firewall); // NULL if that worked

// These are in src/impl/kernel/firewall_text.c. A rule is like "allow tcp 22 from 192.168.1.0/24".
#define FIREWALL_TEXT_SIZE 96
bool firewall_read_rule(const char* text, struct FirewallRule* rule);
void firewall_write_rule(const struct FirewallRule* rule, char text[FIREWALL_TEXT_SIZE]);
bool firewall_is_same_rule(const struct FirewallRule* a, const struct FirewallRule* b);
