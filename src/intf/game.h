#pragma once

#include <stdint.h>

// What programs can use for games: their own screen, keys without waiting, and
// sound. Only the program in the foreground gets them. A game in the background
// waits as soon as it wants to show something.

// Show a picture of 80 x 25 cells. Address 0 goes back to the normal screen.
int64_t game_show(uint64_t address);

// Change how characters look, in this program only. 16 bytes for each.
int64_t game_set_characters(uint64_t first, uint64_t count, uint64_t address);

int64_t game_next_key(); // 0 if no key was pressed
int64_t game_is_key_down(uint64_t key);
int64_t game_beep(uint64_t frequency, uint64_t milliseconds);

// Call after another program comes to the foreground.
void game_switch();

// Call when the current program ends.
void game_end();
