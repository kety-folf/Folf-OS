#pragma once

#include "list.h"

// Gets the lists from Debian. The last ones stay in /lib/debian, and are only downloaded
// again if there are newer ones. Both of these say what went wrong, and then return false.

bool sources_load();

// Download a package, and check that it is the right one.
bool sources_get(const struct Package* package, struct Buffer* data);
