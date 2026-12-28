#pragma once

// Show the crash screen when the CPU reports a problem, instead of restarting.
// If it was a program's fault, only the program is stopped. Call after
// interrupts_init().
void crash_init();

// Stop everything and show why. For problems the kernel finds by itself.
__attribute__((noreturn)) void crash(const char* reason);
