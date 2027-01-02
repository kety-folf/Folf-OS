#pragma once

#include "installed.h"

// On Debian, packages bring scripts that run after installing. This doesn't run those, but
// does the few steps that programs with windows can't do without.

// This package changes, so do its steps again.
void setup_note(const struct Installed* installed);

// Before removing packages: take away what their steps made.
void setup_clean();

// Do all steps that are needed. Problems are shown, but never stop anything.
void setup_run();
