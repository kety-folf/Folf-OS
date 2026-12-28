#pragma once

#include <stdbool.h>

#define KEY_STOP 3

// Call after interrupts_init().
void keyboard_init();

// Set a function to call again and again while the shell waits for a key.
void keyboard_set_idle(void (*idle)());

// Was Ctrl+Z pressed since the last call?
bool keyboard_take_background_key();

// Wait for a key press and return its character. Tasks in the background wait
// until they are in the foreground. KEY_STOP means Ctrl+C.
char keyboard_read_char();
