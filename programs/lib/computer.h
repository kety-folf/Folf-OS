#pragma once

#include "folf.h"

// About the computer, and the programs that run on it. This needs Folf-OS 2.0 or newer.

#define COMPUTER_MOST_PROCESSORS 16
#define COMPUTER_MOST_DISKS 8

struct ComputerDisk {
    char name[48];
    uint64_t size; // bytes
};

// The kernel has the same struct (see src/intf/computer_call.h).
struct ComputerDetails {
    // What doesn't change
    char version[16]; // of Folf-OS, like "2.0"
    uint32_t version_number;
    uint32_t has_uefi; // and otherwise a BIOS
    char processor[52];
    char machine[16]; // who made the virtual machine, or empty
    uint32_t processors;
    uint32_t megahertz;
    uint64_t memory; // bytes, as all others
    uint64_t kernel_size;
    uint32_t screen_width; // 0 on the text screen
    uint32_t screen_height;
    char network_card[48]; // empty if there is none
    uint8_t network_number[8]; // the first 6 are its MAC address
    uint32_t num_disks;
    uint32_t is_admin;
    struct ComputerDisk disks[COMPUTER_MOST_DISKS];
    char user[16]; // empty in portable mode

    // What does
    uint32_t has_cable;
    uint32_t address; // on the network: 192.168.1.2 is 0xC0A80102, and 0 is none
    uint64_t time_on; // ms
    uint64_t memory_free;
    uint64_t cycles; // a fast clock. The work of programs is measured with it.
    uint64_t rest[COMPUTER_MOST_PROCESSORS]; // cycles that each processor had nothing to do
};

#define COMPUTER_MOST_PROGRAMS 96

struct RunningProgram {
    uint32_t id; // never used again for another one
    uint32_t number; // the same as for the command "stop"
    uint32_t threads;
    uint32_t is_linux;
    uint32_t is_system; // a part of Folf-OS that can't be ended
    uint32_t is_you; // the one that asks
    uint64_t work; // cycles
    uint64_t memory; // bytes
    uint64_t time; // ms since it started
    char name[24];
};

bool computer_details(struct ComputerDetails* details); // false if this Folf-OS is too old

// Returns how many there are.
int computer_programs(struct RunningProgram programs[COMPUTER_MOST_PROGRAMS]);

// Ask a program to end. One for Linux may ignore that, unless it is forced. False if it
// isn't there any more.
bool computer_end_program(uint32_t id, bool is_forced);
