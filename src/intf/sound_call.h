#pragma once

#include <stdint.h>

// The calls of programs for sound. programs/lib/sound.h has the same struct.

struct SoundDetails {
    uint32_t has_card;
    uint32_t volume; // in percent
    uint32_t is_muted;
    uint32_t queued; // frames of this program that nobody has heard yet
    char card[40];
    uint32_t is_background; // this program was started with &, so it can't read keys
};

int64_t sound_call_get(uint64_t address, uint64_t size);

// Play frames after those that are already waiting. With can_wait, all of them are taken, unless
// the program is stopped. Returns how many were.
int64_t sound_call_write(uint64_t address, uint64_t count, uint64_t can_wait);

enum SoundChange {
    SOUND_SET_VOLUME, // in percent
    SOUND_SET_MUTED,
    SOUND_FORGET, // what nobody has heard yet
};

int64_t sound_call_change(uint64_t what, uint64_t value);
