#pragma once

#include "fat.h"
#include "net.h"

#include <stddef.h>

// The network setup that an admin has chosen, in a file for everyone on this computer:
//
//   name folf-os
//   address 192.168.1.50
//   mask 255.255.255.0
//   router 192.168.1.1
//   ipv6 2001:db8::50/64
//   router6 fe80::1
//   dns 1.1.1.1
//   dns 2001:db8::53
//
// Without an address, the network says what to use. IPv6 can also be "off". Each line can be left out.
#define NETWORK_SETUP_PATH "/boot/network.txt"

// What is wrong with a setup. These numbers must match programs/lib/network.h.
enum SetupProblem {
    SETUP_FINE,
    SETUP_BAD_ADDRESS,
    SETUP_BAD_MASK,
    SETUP_BAD_ROUTER,
    SETUP_BAD_NAME_SERVER,
    SETUP_BAD_COMPUTER_NAME,
    SETUP_BAD_IP6_ADDRESS,
};

enum SetupProblem network_setup_check(const struct NetSetup* setup);
const char* network_setup_problem(enum SetupProblem problem);

// Read the text. Something that makes no sense gives the normal setup.
void network_setup_read(const char* text, size_t length, struct NetSetup* setup);

// Read "auto", "off" or an address like 2001:db8::50/64 into it. False if it is none of them.
bool network_setup_read_ip6(const char* text, struct NetSetup* setup);

#define NETWORK_SETUP_TEXT_SIZE 400
size_t network_setup_write(const struct NetSetup* setup, char text[NETWORK_SETUP_TEXT_SIZE]); // returns the length

// Call once if Folf-OS is installed. Without it, the setup is forgotten at shutdown.
void network_setup_start(struct FatVolume* volume);

// Use this one, and remember it. Check it first.
enum FatResult network_setup_change(const struct NetSetup* setup);
