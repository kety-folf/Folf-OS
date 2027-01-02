#pragma once

#include "net.h"

// Look up the address of a name such as "github.com". It can have one of each kind.
enum NetResult dns_find(const char* name, bool is_ip6, struct NetAddress* address);
