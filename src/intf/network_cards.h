#pragma once

#include "network_card.h"

// All network cards of this computer. net.c uses one of them at a time.

#define MOST_NETWORK_CARDS 8

bool network_cards_add(struct NetworkCard* card); // false if there are too many
void network_cards_remove(struct NetworkCard* card); // call net_forget_card too
void network_cards_clear();
int network_cards_count();

// The best one to use: with a cable, and otherwise the same as before. NULL if there is none.
struct NetworkCard* network_cards_choose(struct NetworkCard* old);
