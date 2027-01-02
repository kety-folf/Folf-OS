#pragma once

#include <stdbool.h>
#include <stdint.h>

#define KEY_STOP 3
#define KEY_END_OF_INPUT 4 // Ctrl+D

// Call after interrupts_init().
void keyboard_init();
bool keyboard_exists();

// For usb_input.c: how many keyboards with USB there are, and what one did. The key is a
// number that PS/2 keyboards send ("scan code"), and extended ones come after 0xE0. Only
// for the interrupts of the first processor, like those of other keyboards.
void keyboard_count_others(int change);
void keyboard_handle_key(uint8_t key, bool is_extended, bool is_pressed);

// For crash.c: the next key restarts the computer.
void keyboard_start_crash();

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

// ---- For the desktop ----
#define KEY_NEXT_WINDOW 134 // Alt+Tab or Ctrl+Tab
#define KEY_CLOSE_WINDOW 135 // Alt+F4
#define KEY_MENU 136 // Ctrl+Esc, or the key with a logo
#define KEY_FULL_SCREEN 137 // Alt+Enter
#define KEY_MAXIMIZE 138 // Alt+F10
#define KEY_MINIMIZE 139 // Alt+F9
#define KEY_TASK_MANAGER 148 // Ctrl+Shift+Esc

// ---- For programs that use their whole window (see app_screen.h) ----
// They also get the arrows. Programs know these numbers, so they must not change.
#define KEY_PAGE_UP 140
#define KEY_PAGE_DOWN 141
#define KEY_HOME 142
#define KEY_END 143
#define KEY_DELETE 144
#define KEY_BACK_TAB 145 // Shift+Tab
#define KEY_CLICK 147 // of the mouse, for programs that want them
#define KEY_CHANGED 146 // not a key: the window has another size, or was hidden
#define KEY_WHEEL_UP 149 // of the mouse, one for each step
#define KEY_WHEEL_DOWN 150
#define KEY_HELD 151 // the mouse moved with its button down
#define KEY_DROP 152 // files were dropped here (see clipboard.h)
#define KEY_LET_GO 154 // the button, and nothing was dragged
#define KEY_ASK_CLOSE 153 // someone wants to close the window

// Keep these keys for the desktop, or all keys while its menu is open.
void keyboard_set_desktop(bool is_running, bool wants_all);
int keyboard_next_desktop_key(); // or 0

// For windows whose programs want to know when each key goes down and up (see
// pixel_windows.h). The desktop still gets its own keys.
struct RawKey {
    uint16_t key; // as in keyboard_handle_key, and RAW_EXTENDED
    bool is_pressed;
    uint8_t held; // before this key: 1 is Shift, 2 Caps Lock, 4 Ctrl, 8 Alt
};
#define RAW_EXTENDED 0x100
void keyboard_keep_raw(bool is_wanted);
bool keyboard_next_raw(struct RawKey* key); // false if there is none
uint8_t keyboard_held();

// ---- For typing ----

// Type something in the focused window, like a key does. False if there is no room now.
bool keyboard_type(char character);

bool keyboard_is_caps_lock_on();

// Is there something to read?
bool keyboard_has_typed();

// Set a function to call again and again while a command line waits for a key.
void keyboard_set_idle(void (*idle)());

// Was Ctrl+C pressed in the shell since the last call? If so, also forget the
// other keys. For commands that take long.
bool keyboard_take_stop_key();

// Wait for a key press and return its character. Tasks in the background wait
// until they are in the foreground. KEY_STOP means Ctrl+C, or that the window is
// closing.
char keyboard_read_char();
