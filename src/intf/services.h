#pragma once

#include "drives.h"
#include "service_file.h"

#include <stdbool.h>
#include <stdint.h>

// Programs that run without a window, from the start of the computer until it is switched
// off, no matter who is logged in. Each has a text file in /boot/services (see
// service_file.h), which only admins can change. What it prints goes to a file next to that
// one, like web.log.
//
// A service never has the rights of an admin. It can use the files of its user, and read
// what everyone can.

#define MAX_SERVICES 16
#define SERVICE_MOST_TASKS 32 // programs and threads that one can have
#define SERVICE_MESSAGE_SIZE 64

enum ServiceState {
    SERVICE_STOPPED,
    SERVICE_WAITING, // for another one, or to be started again
    SERVICE_RUNNING,
    SERVICE_STOPPING,
    SERVICE_FAILED,
};

// The task manager has this struct too (see programs/lib/services.h). New
// things can only be added at the end.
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
    SERVICE_LOOK, // only read the files again
    SERVICE_START,
    SERVICE_STOP,
    SERVICE_RESTART,
    SERVICE_TURN_ON, // start it with the computer
    SERVICE_TURN_OFF,
    SERVICE_ADD, // with a new file
    SERVICE_REMOVE,
    SERVICE_END_ALL, // only for services_end()
};

// Start the task that looks after them. Call this once, for the drive Folf-OS is installed on.
void services_begin(struct Drive* drive);

// Stop all of them, and wait until that is done. For switching off.
void services_end();

// Do something, and wait for it. Line is only for SERVICE_ADD. Returns what is wrong, or NULL.
// The caller has to check who asks.
const char* services_do(enum ServiceAction action, const char* name, const char* line);

// The services in the order of their names. False if there are no more.
bool services_get(int number, struct ServiceInfo* info);

// ---- For programs and the command line ----

int64_t service_call_get(uint64_t number, uint64_t address, uint64_t size); // 1, 0 at the end, or a problem
int64_t service_call_do(uint64_t address, uint64_t size);
void command_service(char* what, char* rest);
