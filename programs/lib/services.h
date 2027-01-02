#pragma once

#include "folf.h"

// Programs that run without a window, also when nobody is logged in. This needs Folf-OS 3.0
// or newer. docs/services.md explains how to make one.

// ---- For a program that is a service ----

// Has someone asked this program to end? After the first call, a service gets 5 seconds to
// save its things and end itself when it is stopped or the computer is switched off. So call
// it at the start, and then again and again. sleep_ms() ends early when this changes.
bool stop_is_wanted();

// ---- For the task manager ----

#define SERVICE_NAME_SIZE 24
#define SERVICE_LINE_SIZE 256
#define SERVICE_MESSAGE_SIZE 64
#define SERVICES_MOST 16

enum ServiceState {
    SERVICE_STOPPED,
    SERVICE_WAITING,
    SERVICE_RUNNING,
    SERVICE_STOPPING,
    SERVICE_FAILED,
};

// The kernel has the same struct (see src/intf/services.h).
struct ServiceInfo {
    char name[SERVICE_NAME_SIZE];
    uint32_t state;
    uint32_t starts_at_boot;
    uint32_t task; // its number, or 0
    uint32_t restarts;
    uint64_t time; // ms since it started
    char message[SERVICE_MESSAGE_SIZE]; // why it isn't running, or empty
    char run[64]; // the start of its line
};

enum ServiceAction {
    SERVICE_START = 1,
    SERVICE_STOP,
    SERVICE_RESTART,
    SERVICE_TURN_ON, // start it with the computer
    SERVICE_TURN_OFF,
    SERVICE_ADD,
    SERVICE_REMOVE,
};

int services_list(struct ServiceInfo services[SERVICES_MOST]); // how many there are

// Only for admins. Line is only for SERVICE_ADD, and can be NULL. Returns what is wrong, or
// NULL. The text stays the same until the next call.
const char* services_change(enum ServiceAction action, const char* name, const char* line);
