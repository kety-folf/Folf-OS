#pragma once

#include "installed.h"

// Finds out what has to be installed or updated, and in which order.

struct Step {
    struct Package* package;
    struct Step* next;
};

extern struct Step* plan_first;

// Add a package and everything it needs. If something installed is too old for that, all
// of the others are updated too. Returns false after saying what is missing.
bool plan_add(struct Package* package);
bool plan_add_updates();

// Add what installed packages need but isn't there, because removing it was interrupted.
bool plan_add_missing();

// Installed packages may be from before this knew about something that they also need.
bool plan_renew_needs();

// The names of everything that a package needs, with a space after each.
struct Text plan_needs(const struct Package* package);
