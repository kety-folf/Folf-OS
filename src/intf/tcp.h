#pragma once

#include "net.h"

#include <stdbool.h>
#include <stdint.h>

// TCP: a connection that delivers everything, in order, even if the network
// loses packets. One connection at a time, always started by us.

// Call net_connect() first. Always end with tcp_close, even after a problem.
enum NetResult tcp_connect(uint32_t address, uint16_t port);

// Send data and wait until it has arrived.
enum NetResult tcp_send(const uint8_t* data, uint32_t length);

// Wait until a time from timer_ms() for up to size bytes. *length is 0 if the
// other side has sent everything.
enum NetResult tcp_receive(uint64_t until, uint8_t* data, uint32_t size, uint32_t* length);

void tcp_close();

// Only for net.c: deal with a packet whose checksum is right.
void tcp_packet(uint32_t from, const uint8_t* packet, uint32_t length);
