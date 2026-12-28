#pragma once

// Call after interrupts_init().
void keyboard_init();

// Wait for a key press and return its character.
char keyboard_read_char();
