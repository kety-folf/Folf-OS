#pragma once

#include <stdbool.h>

#define KEY_STOP 3

// Call after interrupts_init().
void keyboard_init();

// Throw away keys that weren't handled. The keyboard sends no more interrupts
// until old data has been read.
void keyboard_forget();

// ---- For games ----
// Keys are numbered like their character without shift, and these:
#define KEY_UP 128
#define KEY_DOWN 129
#define KEY_LEFT 130
#define KEY_RIGHT 131
#define KEY_SHIFT 132
#define KEY_CTRL 133

// The next key that was pressed, or 0. Forgets typed characters, since those
// are the same keys.
int keyboard_next_key();
bool keyboard_is_down(int key);

// Throw away everything that was typed but not read yet.
void keyboard_forget_typed();

// ---- For typing ----

// Set a function to call again and again while the shell waits for a key.
void keyboard_set_idle(void (*idle)());

// Was Ctrl+Z pressed since the last call?
bool keyboard_take_background_key();

// Was Ctrl+C pressed in the shell since the last call? If so, also forget the
// other keys. For commands that take long.
bool keyboard_take_stop_key();

// Wait for a key press and return its character. Tasks in the background wait
// until they are in the foreground. KEY_STOP means Ctrl+C.
char keyboard_read_char();
