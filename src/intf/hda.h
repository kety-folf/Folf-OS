#pragma once

#include <stdbool.h>
#include <stdint.h>

// The sound card of nearly every PC since 2005 (Intel HD Audio; others make them too). It plays
// a round buffer in memory again and again, and sound.c writes what comes next.

#define HDA_BUFFER_FRAMES 16384 // a power of 2; a frame is a number for the left and the right

// Find a card with a speaker or a socket, and let it play the empty buffer. False if there is none.
bool hda_start();
int16_t* hda_buffer();
uint32_t hda_position(); // the frame that is playing now
const char* hda_name();

// Called for every tick of the clock: speakers are quiet while headphones are plugged in.
void hda_tick();

void hda_stop(); // at once, also in a crash
