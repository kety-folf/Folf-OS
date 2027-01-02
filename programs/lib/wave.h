#pragma once

#include "sound.h"

// Reads sound files that end in .wav, and turns them into what sound.h plays.

#define WAVE_BUFFER 32768

struct Wave {
    int file;
    uint32_t rate;
    uint32_t channels;
    uint32_t bytes; // for one number
    bool is_float;
    uint64_t left; // bytes of sound that aren't read yet
    uint64_t frames; // in the whole file, at SOUND_RATE

    uint8_t buffer[WAVE_BUFFER];
    size_t filled;
    size_t used;

    // Most files have another rate, so there are frames in between.
    struct SoundFrame before;
    struct SoundFrame after;
    uint64_t place; // between the two, of SOUND_RATE
    bool is_started;
    bool is_last; // there is nothing after "after"
};

bool wave_is_name(const char* name);

// Returns NULL, or why it can't be played. Close it if that worked.
const char* wave_open(struct Wave* wave, const char* path);

// Returns how many frames there are now: 0 at the end, and less than count only before that.
size_t wave_read(struct Wave* wave, struct SoundFrame* frames, size_t count);

void wave_close(struct Wave* wave);
