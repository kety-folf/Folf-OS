#pragma once

#include <stdbool.h>

// The network has one conversation at a time. Whoever needs it takes it first,
// so that two windows don't mix up their answers.

bool net_take(); // false if someone else has it
void net_release();

// Like net_poll, but leaves packets for whoever is using the network. For
// everyone who is only waiting.
void net_idle();
