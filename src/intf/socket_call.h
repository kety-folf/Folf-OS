#pragma once

#include <stdint.h>

// What our own programs ask for to talk to other programs and computers (see
// programs/lib/connect.h). Results below 0 are problems (see open_files.h).

// Port 0 is for a program on this computer with that name.
int64_t socket_call_connect(uint64_t name_address, uint64_t port);

// Wait for others to connect. Without a name, other computers can too.
int64_t socket_call_serve(uint64_t name_address, uint64_t port);
int64_t socket_call_accept(uint64_t number);

// Wait until one of these files can be read, for this many ms. Below 0 is forever.
// Returns its place in the list, or the count if the time is up.
int64_t socket_call_wait(uint64_t list_address, uint64_t count, int64_t time);

int64_t socket_call_end_writing(uint64_t number);
int64_t socket_call_who(uint64_t number, uint64_t address); // all zeros for IPv6
int64_t socket_call_who_exactly(uint64_t number, uint64_t address);
