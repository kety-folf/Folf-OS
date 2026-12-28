#pragma once

#include "network_card.h"

// Find and start an Intel e1000 network card. NULL if there isn't one.
struct NetworkCard* e1000_find();
