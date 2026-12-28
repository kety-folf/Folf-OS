#pragma once

#include "net.h"

// Look up the address of a name such as "github.com".
enum NetResult dns_find(const char* name, uint32_t* address);
