#pragma once

#include <stdbool.h>
#include <stdint.h>

// The sound chip (codec) behind an HDA controller. It has many small parts (nodes) that can be
// connected in different ways, so first we have to find a way from a socket or a speaker to
// something that turns numbers into sound.

#define HDA_MOST_OUTPUTS 16
#define HDA_STREAM 1 // the number of our sound, for the controller and the chip
#define HDA_FORMAT 0x0011 // 48000 Hz, 16 bits, stereo

struct HdaOutput {
    uint8_t codec;
    uint8_t pin;
    bool is_speaker; // inside the computer: it is quiet while headphones are plugged in
    bool is_headphones;
    bool can_tell; // whether something is plugged in
};

// Send a command and get the answer. False if there is none.
typedef bool (*HdaAsk)(uint32_t command, uint32_t* answer);

// Prepare everything that can play our sound. Returns how many outputs there are. The maker
// and the model are in *id.
int hda_codec_start(uint8_t codec, HdaAsk ask, struct HdaOutput* outputs, int most, uint32_t* id);

const char* hda_codec_maker(uint32_t id);

// Commands for later. The answer to the first has HDA_PLUGGED if something is plugged in.
#define HDA_PLUGGED (1u << 31)
uint32_t hda_ask_plugged(const struct HdaOutput* output);
uint32_t hda_switch_output(const struct HdaOutput* output, bool is_on);
