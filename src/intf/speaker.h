#pragma once

#include <stdint.h>

// The PC speaker can play one tone at a time.

// Start a tone, in Hz, and stop it after a while. Doesn't wait for that.
void speaker_play(uint32_t frequency, uint32_t milliseconds);
void speaker_stop();

// Called for every tick of the clock.
void speaker_tick();
