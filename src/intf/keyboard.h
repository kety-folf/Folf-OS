#pragma once

#include <stdbool.h>

#define KEY_STOP 3

// Call after interrupts_init().
void keyboard_init();

// Set a function to call again and again while waiting for a key.
void keyboard_set_idle(void (*idle)());

// Ctrl+C asks the running program to stop. This stays true until cleared.
bool keyboard_is_stop_wanted();
void keyboard_clear_stop();

// Wait for a key press and return its character. Ctrl+C is KEY_STOP.
char keyboard_read_char();
