#include "sound.h"
#include "hda.h"
#include "interrupts.h"
#include "memory.h"
#include "string.h"
#include "tasks.h"

#include <stddef.h>

// The clock calls sound_tick 1000 times a second. It adds up the next numbers of all programs,
// and writes them a little ahead of what the card plays.

#define MOST_SOUNDS 8 // at the same time
#define CHANNELS 2
#define AHEAD 1920 // frames, which is 40 ms, as some ticks are late
#define AT_ONCE 64 // frames
#define GAIN_NORMAL 65536
#define BEEP_HEIGHT 5000 // of 32767
#define GOES_BACK 1024 // frames. Some cards show a place that is a little too early.

struct Sound {
    bool is_used;
    bool is_ending; // and is free when all of it was played
    uint32_t program; // its id
    int16_t* frames; // stays here for the next one
    uint64_t written; // in frames, since it started
    uint64_t played;
};

static struct Sound sounds[MOST_SOUNDS];
static bool has_card = false;
static int16_t* buffer;
static uint32_t last_position = 0;
static uint32_t ahead = 0; // how much is ready for the card
static uint32_t volume = 70;
static bool is_muted = false;
static volatile uint32_t beep_left = 0; // frames
static uint32_t beep_place = 0;
static uint32_t beep_step;

// The clock can't wait for a task, so nobody may keep this for long.
static volatile bool is_locked = false;

static bool try_lock() {
    return !__atomic_exchange_n(&is_locked, true, __ATOMIC_ACQUIRE);
}

static bool lock() {
    bool were_enabled = interrupts_disable();

    while (!try_lock()) {
        __asm__ volatile ("pause");
    }
    return were_enabled;
}

static void release() {
    __atomic_store_n(&is_locked, false, __ATOMIC_RELEASE);
}

static void unlock(bool were_enabled) {
    release();
    if (were_enabled) {
        interrupts_enable();
    }
}

void sound_start() {
    if (hda_start()) {
        buffer = hda_buffer();
        last_position = hda_position();
        has_card = true;
    }
}

bool sound_has_card() {
    return has_card;
}

const char* sound_card_name() {
    return has_card ? hda_name() : "";
}

void sound_halt() {
    if (has_card) {
        hda_stop();
    }
}

// ---- Volume ----

void sound_set_volume(uint32_t new_volume, bool new_is_muted) {
    volume = new_volume < SOUND_MOST_VOLUME ? new_volume : SOUND_MOST_VOLUME;
    is_muted = new_is_muted;
}

uint32_t sound_volume() {
    return volume;
}

bool sound_is_muted() {
    return is_muted;
}

// People hear a square as steps of the same size.
static int64_t get_gain() {
    return is_muted ? 0 : (int64_t) volume * volume * GAIN_NORMAL / (SOUND_MOST_VOLUME * SOUND_MOST_VOLUME);
}

// ---- Mixing ----

static void add_sound(struct Sound* sound, int32_t* mix, uint32_t count) {
    uint64_t waiting = sound->written - sound->played;
    uint32_t length = waiting < count ? waiting : count;

    for (uint32_t i = 0; i < length; i++) {
        const int16_t* frame = &sound->frames[(sound->played + i) % SOUND_QUEUE * CHANNELS];

        mix[i * CHANNELS] += frame[0];
        mix[i * CHANNELS + 1] += frame[1];
    }
    sound->played += length;
    if (sound->is_ending && sound->played == sound->written) {
        sound->is_used = false;
    }
}

static void add_beep(int32_t* mix, uint32_t count) {
    uint32_t left = beep_left;
    uint32_t length = left < count ? left : count;

    for (uint32_t i = 0; i < length; i++) {
        int32_t value = beep_place >> 31 ? -BEEP_HEIGHT : BEEP_HEIGHT;

        mix[i * CHANNELS] += value;
        mix[i * CHANNELS + 1] += value;
        beep_place += beep_step;
    }
    if (length > 0) {
        beep_left = left - length;
    }
}

static void write_next(uint32_t position, uint32_t count) {
    int32_t mix[AT_ONCE * CHANNELS];
    int64_t gain = get_gain();

    memset(mix, 0, sizeof(mix));
    for (int i = 0; i < MOST_SOUNDS; i++) {
        if (sounds[i].is_used) {
            add_sound(&sounds[i], mix, count);
        }
    }
    add_beep(mix, count);
    for (uint32_t i = 0; i < count * CHANNELS; i++) {
        int64_t value = mix[i] * gain / GAIN_NORMAL;

        value = value > INT16_MAX ? INT16_MAX : value < INT16_MIN ? INT16_MIN : value;
        buffer[(position * CHANNELS + i) % (HDA_BUFFER_FRAMES * CHANNELS)] = value;
    }
}

// Find out how far the card is.
static void follow_card() {
    uint32_t position = hda_position();
    uint32_t played = (position - last_position) % HDA_BUFFER_FRAMES;

    if (played > HDA_BUFFER_FRAMES - GOES_BACK) {
        return;
    }
    last_position = position;
    // after a long wait it played old things, and this starts again
    ahead = played < ahead ? ahead - played : 0;
}

void sound_tick() {
    if (!has_card) {
        return;
    }
    hda_tick();
    if (!try_lock()) {
        return; // another processor is busy with it, and there is enough for now
    }
    follow_card();
    while (ahead < AHEAD) {
        uint32_t count = AHEAD - ahead < AT_ONCE ? AHEAD - ahead : AT_ONCE;

        write_next(last_position + ahead, count);
        ahead += count;
    }
    release();
}

// ---- Programs ----

// With the lock
static struct Sound* find(uint32_t program) {
    for (int i = 0; i < MOST_SOUNDS; i++) {
        if (sounds[i].is_used && !sounds[i].is_ending && sounds[i].program == program) {
            return &sounds[i];
        }
    }
    return NULL;
}

static uint32_t get_program() {
    return tasks_program(tasks_current())->id;
}

static struct Sound* add(uint32_t program) {
    struct Sound* sound = NULL;
    bool were_enabled = lock();

    for (int i = 0; i < MOST_SOUNDS && sound == NULL; i++) {
        sound = !sounds[i].is_used ? &sounds[i] : NULL;
    }
    unlock(were_enabled);
    if (sound == NULL) {
        return NULL;
    }

    // only tasks take one, and they have the lock of the kernel
    if (sound->frames == NULL) {
        sound->frames = memory_alloc(SOUND_QUEUE * CHANNELS * sizeof(int16_t));
    }
    if (sound->frames == NULL) {
        return NULL;
    }
    sound->program = program;
    sound->is_ending = false;
    sound->written = 0;
    sound->played = 0;
    were_enabled = lock();
    sound->is_used = true;
    unlock(were_enabled);
    return sound;
}

int64_t sound_write(const int16_t* frames, uint64_t count) {
    bool were_enabled = lock();
    struct Sound* sound = find(get_program());
    uint64_t space = sound != NULL ? SOUND_QUEUE - (sound->written - sound->played) : SOUND_QUEUE;

    unlock(were_enabled);
    if (sound == NULL) {
        sound = add(get_program());
    }
    if (sound == NULL) {
        return -1;
    }

    // the clock doesn't look at this part yet
    uint32_t length = count < space ? count : space;
    uint32_t start = sound->written % SOUND_QUEUE;
    uint32_t first = length < SOUND_QUEUE - start ? length : SOUND_QUEUE - start;
    memcpy(sound->frames + start * CHANNELS, frames, first * CHANNELS * sizeof(int16_t));
    memcpy(sound->frames, frames + first * CHANNELS, (length - first) * CHANNELS * sizeof(int16_t));
    were_enabled = lock();
    sound->written += length;
    unlock(were_enabled);
    return length;
}

uint32_t sound_queued() {
    bool were_enabled = lock();
    const struct Sound* sound = find(get_program());
    uint32_t queued = sound != NULL ? sound->written - sound->played : 0;

    unlock(were_enabled);
    return queued;
}

void sound_forget() {
    bool were_enabled = lock();
    struct Sound* sound = find(get_program());

    if (sound != NULL) {
        sound->written = sound->played;
    }
    unlock(were_enabled);
}

void sound_end(bool keep) {
    bool were_enabled = lock();
    struct Sound* sound = find(get_program());

    if (sound != NULL) {
        sound->is_ending = true;
        sound->is_used = keep && sound->written != sound->played;
    }
    unlock(were_enabled);
}

// ---- Beeps ----

bool sound_beep(uint32_t frequency, uint32_t milliseconds) {
    if (!has_card) {
        return false;
    }

    bool were_enabled = lock();
    beep_step = ((uint64_t) frequency << 32) / SOUND_RATE;
    beep_place = 0;
    beep_left = (uint64_t) milliseconds * SOUND_RATE / 1000;
    unlock(were_enabled);
    return true;
}

void sound_stop_beep() {
    beep_left = 0; // also in a crash, where nobody can wait for the lock
}
