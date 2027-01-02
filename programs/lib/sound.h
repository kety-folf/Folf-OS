#pragma once

#include "folf.h"

// Playing sound. This needs Folf-OS 4.0 or newer, and a sound card. Several programs can play
// something at the same time.

#define SOUND_RATE 48000 // frames in a second
#define SOUND_QUEUE 16384 // how many frames can wait to be played
#define SOUND_MOST_VOLUME 100

// What the two speakers do at one moment
struct SoundFrame {
    int16_t left;
    int16_t right;
};

// The kernel has the same struct (see src/intf/sound_call.h).
struct SoundDetails {
    uint32_t has_card;
    uint32_t volume; // in percent
    uint32_t is_muted;
    uint32_t queued; // frames of this program that nobody has heard yet
    char card[40];
    uint32_t is_background; // this program was started with &, so it can't read keys
};

bool sound_details(struct SoundDetails* details); // false if this Folf-OS is too old

// Play this after what you gave before. It returns once all of it is waiting, up to a third of
// a second before it is heard, and it is still played when your program ends. Returns how many
// frames were taken, or a problem below 0.
int64_t sound_play(const struct SoundFrame* frames, size_t count);

// The same without waiting: what doesn't fit yet is left out.
int64_t sound_play_now(const struct SoundFrame* frames, size_t count);

void sound_forget(); // what nobody has heard yet
const char* sound_problem(int64_t problem);

// ---- Volume ----
// Of everything. settings.txt remembers it for each person.

struct SoundOptions {
    int volume;
    bool is_muted;
};

void sound_load(struct SoundOptions* options); // the normal ones if there is no file
bool sound_save(const struct SoundOptions* options);
bool sound_use(const struct SoundOptions* options);
