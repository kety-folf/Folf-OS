#pragma once

#include <stdbool.h>

// Getting an address, looking up names and the simple functions in tcp.h are for one task
// at a time. Whoever needs them takes the network first, so that two windows don't mix up
// their answers. Connections and sockets don't need this.

bool net_take(); // false if someone else has it
void net_release();
