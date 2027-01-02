#pragma once

#include <stdbool.h>
#include <stdint.h>

// Mixes the sound of all programs, and gives it to the sound card in time. Everything is 48000
// Hz, 16 bits and stereo: a frame is a number for the left and one for the right. Programs can
// write what comes next up to SOUND_QUEUE frames early.

#define SOUND_RATE 48000
#define SOUND_QUEUE 16384 // a third of a second
#define SOUND_MOST_VOLUME 100

// Look for a sound card. Without one, everything else here does nothing.
void sound_start();
bool sound_has_card();
const char* sound_card_name();

// Called for every tick of the clock.
void sound_tick();

void sound_set_volume(uint32_t volume, bool is_muted); // in percent
uint32_t sound_volume();
bool sound_is_muted();

// For the program that runs now. Returns how many frames were taken: less than count if the rest
// doesn't fit yet. -1 if too many programs play something, or there is no memory.
int64_t sound_write(const int16_t* frames, uint64_t count);
uint32_t sound_queued(); // how many frames of it nobody has heard yet
void sound_forget(); // those, when it pauses

// When a program ends. What it wrote is still played, unless it was stopped.
void sound_end(bool keep);

// A simple tone, instead of the speaker that old PCs have. False if there is no sound card.
bool sound_beep(uint32_t frequency, uint32_t milliseconds);
void sound_stop_beep();

void sound_halt(); // at once, for a crash
