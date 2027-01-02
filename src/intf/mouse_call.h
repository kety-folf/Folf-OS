#pragma once

#include <stdint.h>

// A system call: how the mouse works for the person who uses the desktop now. It is
// forgotten when they sign out, so "settings apply" says it again (see background.h in
// programs/lib). Speed is from 1 to 5.
int64_t mouse_call_change(uint64_t speed, uint64_t is_wheel_reversed, uint64_t is_left_handed);
