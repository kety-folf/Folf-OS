#pragma once

#include "fat.h"
#include "firewall_text.h"

#include <stdbool.h>
#include <stdint.h>

// Decides what may come in from the network, and where programs may go. When it is on:
//
// - Others can only start something with us on ports with an "allow" rule.
// - Answers to what programs here have sent always get in.
// - Programs can go anywhere, except where a "block" rule says no.
//
// Programs on this computer can always reach each other. It doesn't change connections that are
// open already.

const struct Firewall* firewall_now();

// For connections.c and udp.c. The protocol is FIREWALL_TCP or FIREWALL_UDP.
bool firewall_lets_in(uint8_t protocol, struct NetAddress from, uint16_t from_port, uint16_t our_port);
bool firewall_lets_out(uint8_t protocol, struct NetAddress to, uint16_t port);
bool firewall_answers_ping();

// A single packet goes out, so an answer to it may come back for a while.
void firewall_expect_answer(struct NetAddress from, uint16_t from_port, uint16_t our_port);

// What was blocked lately, only if it would have reached a program. For what comes in, the port
// is ours.
struct FirewallBlocked {
    struct NetAddress address;
    uint16_t port;
    uint8_t protocol;
    uint8_t is_outgoing;
    uint32_t count;
    uint32_t seconds; // ago
};
#define FIREWALL_MOST_BLOCKED 16

void firewall_was_blocked(bool is_outgoing, uint8_t protocol, struct NetAddress address, uint16_t port);
int firewall_get_blocked(struct FirewallBlocked blocked[FIREWALL_MOST_BLOCKED]); // the last one first

// ---- The file (firewall_file.c) ----

// What an admin has chosen, with one rule in each line:
//
//   firewall on
//   ping on
//   allow tcp 22
#define FIREWALL_PATH "/boot/firewall.txt"
#define FIREWALL_NEW_PATH "/boot/firewall.new"

void firewall_use(const struct Firewall* firewall);
bool firewall_is_good(const struct Firewall* firewall);

// Call once if Folf-OS is installed. Without it, the rules are forgotten at shutdown.
void firewall_start(struct FatVolume* volume);

// Use these rules, and remember them. Check them first.
enum FatResult firewall_change(const struct Firewall* firewall);
