#pragma once

// Call after interrupts_init().
void keyboard_init();

// Set a function to call again and again while waiting for a key.
void keyboard_set_idle(void (*idle)());

// Wait for a key press and return its character.
char keyboard_read_char();
