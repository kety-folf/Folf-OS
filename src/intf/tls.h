#pragma once

#include "net.h"

#include <stdint.h>

// TLS 1.3, the S in HTTPS: a TCP connection that others can't read or change.
//
// It does NOT check who the server is. Someone who controls the network could
// pretend to be it. So anything that matters needs its own signature.

// Use these instead of the ones in tcp.h. They work the same way.
enum NetResult tls_connect(struct NetAddress address, uint16_t port, uint32_t limit, const char* host);
enum NetResult tls_send(const uint8_t* data, uint32_t length);
enum NetResult tls_receive(uint64_t until, uint8_t* data, uint32_t size, uint32_t* length);
void tls_close();
