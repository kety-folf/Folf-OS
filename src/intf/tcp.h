#pragma once

#include "net.h"

#include <stdbool.h>
#include <stdint.h>

// TCP: a connection that delivers everything, in order, even if the network
// loses packets. This is the simple way: one connection at a time, always started
// by us, and these functions wait. See connections.h for more.

// Call net_connect() first. Always end with tcp_close, even after a problem.
// The limit is in ms, or 0 for the usual one.
enum NetResult tcp_connect(struct NetAddress address, uint16_t port, uint32_t limit);

// Send data and wait until it has arrived.
enum NetResult tcp_send(const uint8_t* data, uint32_t length);

// Wait until a time from timer_ms() for up to size bytes. *length is 0 if the
// other side has sent everything.
enum NetResult tcp_receive(uint64_t until, uint8_t* data, uint32_t size, uint32_t* length);

void tcp_close();
