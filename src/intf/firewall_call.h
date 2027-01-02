#pragma once

#include "firewall.h"

#include <stdint.h>

// What programs can ask about the firewall. programs/lib/firewall.h has the same struct.
struct FirewallDetails {
    uint32_t may_change; // only admins can
    uint32_t num_blocked;
    struct FirewallBlocked blocked[FIREWALL_MOST_BLOCKED];
    struct Firewall firewall;
};

int64_t firewall_call_get(uint64_t address, uint64_t size);
int64_t firewall_call_change(uint64_t address, uint64_t size);

// The shell command. It gets the word after the name and everything after that, or NULL.
void command_firewall(char* what, char* rest);
