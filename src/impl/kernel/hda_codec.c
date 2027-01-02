#include "hda_codec.h"
#include "timer.h"

#include <stddef.h>

// Commands: the chip, the node, and then a long one with 8 bits or a short one with 16
#define LONG_COMMAND(command, value) ((uint32_t) (command) << 8 | (value))
#define SHORT_COMMAND(command, value) ((uint32_t) (command) << 16 | (value))
#define GET_PARAMETER 0xF00
#define GET_CONNECTIONS 0xF02
#define GET_POWER 0xF05
#define GET_PLUGGED 0xF09
#define GET_BOARD_INFO 0xF1C
#define SET_CONNECTION 0x701
#define SET_POWER 0x705
#define SET_STREAM 0x706
#define SET_PIN 0x707
#define SET_AMPLIFIER_POWER 0x70C
#define SET_FORMAT 0x2
#define SET_VOLUME 0x3

#define PARAMETER_ID 0x00
#define PARAMETER_NODES 0x04
#define PARAMETER_GROUP 0x05
#define PARAMETER_NODE 0x09
#define PARAMETER_PIN 0x0C
#define PARAMETER_INPUT_VOLUME 0x0D
#define PARAMETER_CONNECTIONS 0x0E
#define PARAMETER_VOLUME 0x12
#define GROUP_SOUND 1

// What a node is, and can do
#define NODE_KIND(node) ((node) >> 20 & 15)
#define KIND_CONVERTER 0 // numbers to sound
#define KIND_MIXER 2
#define KIND_CHOOSER 3
#define KIND_PIN 4
#define NODE_INPUT_VOLUME (1 << 1)
#define NODE_OUTPUT_VOLUME (1 << 2)
#define NODE_OWN_VOLUME (1 << 3) // and not that of the group
#define NODE_CONNECTIONS (1 << 8)
#define NODE_DIGITAL (1 << 9)
#define NODE_POWER (1 << 10)

#define PIN_PLUGGED (1 << 2)
#define PIN_OUTPUT (1 << 4)
#define PIN_HDMI (1 << 7)
#define PIN_AMPLIFIER (1 << 16)
#define PIN_DISPLAY_PORT (1 << 24)
#define PIN_ON 0x40
#define PIN_HEADPHONES 0x80

// What the maker of the computer connected to a pin
#define BOARD_CONNECTION(info) ((info) >> 30)
#define CONNECTION_NONE 1
#define CONNECTION_INSIDE 2
#define BOARD_DEVICE(info) ((info) >> 20 & 15)
#define DEVICE_LINE_OUT 0
#define DEVICE_SPEAKER 1
#define DEVICE_HEADPHONES 2
#define BOARD_CANT_TELL (1 << 8)

#define VOLUME_OUTPUT 0x8000
#define VOLUME_INPUT 0x4000
#define VOLUME_BOTH_SIDES 0x3000
#define VOLUME_MUTE 0x80

#define MOST_CONNECTIONS 32
#define MOST_STEPS 8 // from a pin to the converter
#define TIME_POWER 200 // ms

struct Chip {
    uint8_t codec;
    uint8_t group;
    uint8_t first;
    uint8_t end;
    HdaAsk ask;
};

static uint32_t make_command(uint8_t codec, uint8_t node, uint32_t command) {
    return (uint32_t) codec << 28 | (uint32_t) node << 20 | command;
}

// Returns 0 if there is no answer.
static uint32_t ask(const struct Chip* chip, uint8_t node, uint32_t command) {
    uint32_t answer = 0;

    return chip->ask(make_command(chip->codec, node, command), &answer) ? answer : 0;
}

static uint32_t get(const struct Chip* chip, uint8_t node, uint8_t parameter) {
    return ask(chip, node, LONG_COMMAND(GET_PARAMETER, parameter));
}

// Returns how many there are. An entry can also mean "all from the one before to this one".
static int get_connections(const struct Chip* chip, uint8_t node, uint8_t* list) {
    uint32_t length = get(chip, node, PARAMETER_CONNECTIONS);
    int bits = length & 0x80 ? 16 : 8;
    int per_answer = 32 / bits;
    uint32_t answer = 0;
    int count = 0;

    length &= 0x7F;
    for (uint32_t i = 0; i < length; i++) {
        if (i % per_answer == 0) {
            answer = ask(chip, node, LONG_COMMAND(GET_CONNECTIONS, i));
        }

        uint32_t entry = answer >> i % per_answer * bits & ((1u << bits) - 1);
        bool is_range = entry >> (bits - 1);
        uint32_t other = entry & ((1u << (bits - 1)) - 1);
        uint32_t from = is_range && count > 0 ? list[count - 1] + 1u : other;
        for (uint32_t number = from; number <= other && number < chip->end && count < MOST_CONNECTIONS; number++) {
            list[count++] = number;
        }
    }
    return count;
}

static void switch_on(const struct Chip* chip, uint8_t node) {
    uint64_t start = timer_ms();

    ask(chip, node, LONG_COMMAND(SET_POWER, 0));
    while ((ask(chip, node, LONG_COMMAND(GET_POWER, 0)) >> 4 & 15) != 0 && timer_ms() - start < TIME_POWER) {
        timer_rest();
    }
}

// The volume at which an amplifier changes nothing. The mixer does the rest.
static uint32_t normal_volume(const struct Chip* chip, uint8_t node, uint32_t abilities, uint8_t parameter) {
    return get(chip, abilities & NODE_OWN_VOLUME ? node : chip->group, parameter) & 0x7F;
}

// Let one connection through. All others of a mixer could be a microphone.
static void open_connection(const struct Chip* chip, uint8_t node, uint32_t abilities, int chosen, int count) {
    bool is_mixer = NODE_KIND(abilities) == KIND_MIXER;

    if (count > 1 && !is_mixer) {
        ask(chip, node, LONG_COMMAND(SET_CONNECTION, chosen));
    }
    if (!(abilities & NODE_INPUT_VOLUME) || NODE_KIND(abilities) == KIND_PIN) {
        return;
    }
    uint32_t volume = normal_volume(chip, node, abilities, PARAMETER_INPUT_VOLUME);
    for (int i = 0; i < count && i < 16; i++) {
        if (is_mixer || i == chosen) {
            ask(chip, node, SHORT_COMMAND(SET_VOLUME, VOLUME_INPUT | VOLUME_BOTH_SIDES | i << 8 | (i == chosen ? volume : VOLUME_MUTE)));
        }
    }
}

// Find a converter behind this node, and open the way to it. False if there is none.
static bool connect(const struct Chip* chip, uint8_t node, int steps) {
    uint32_t abilities = get(chip, node, PARAMETER_NODE);
    uint32_t kind = NODE_KIND(abilities);
    uint8_t list[MOST_CONNECTIONS];

    if (kind == KIND_CONVERTER) {
        if (abilities & NODE_DIGITAL) {
            return false;
        }
    } else {
        bool can_pass = kind == KIND_MIXER || kind == KIND_CHOOSER || (kind == KIND_PIN && steps == 0);
        if (!can_pass || !(abilities & NODE_CONNECTIONS) || steps >= MOST_STEPS) {
            return false;
        }

        int count = get_connections(chip, node, list);
        int chosen = 0;
        while (chosen < count && !connect(chip, list[chosen], steps + 1)) {
            chosen++;
        }
        if (chosen == count) {
            return false;
        }
        open_connection(chip, node, abilities, chosen, count);
    }

    if (abilities & NODE_POWER) {
        switch_on(chip, node);
    }
    if (abilities & NODE_OUTPUT_VOLUME) {
        ask(chip, node, SHORT_COMMAND(SET_VOLUME, VOLUME_OUTPUT | VOLUME_BOTH_SIDES | normal_volume(chip, node, abilities, PARAMETER_VOLUME)));
    }
    if (kind == KIND_CONVERTER) {
        ask(chip, node, SHORT_COMMAND(SET_FORMAT, HDA_FORMAT));
        ask(chip, node, LONG_COMMAND(SET_STREAM, HDA_STREAM << 4));
    }
    return true;
}

// Can we use this pin, and what is there?
static bool read_pin(const struct Chip* chip, uint8_t node, struct HdaOutput* output) {
    uint32_t abilities = get(chip, node, PARAMETER_NODE);

    if (NODE_KIND(abilities) != KIND_PIN || (abilities & NODE_DIGITAL)) {
        return false;
    }
    uint32_t pin = get(chip, node, PARAMETER_PIN);
    uint32_t board = ask(chip, node, LONG_COMMAND(GET_BOARD_INFO, 0));
    uint32_t device = BOARD_DEVICE(board);
    if (!(pin & PIN_OUTPUT) || (pin & (PIN_HDMI | PIN_DISPLAY_PORT)) || BOARD_CONNECTION(board) == CONNECTION_NONE || device > DEVICE_HEADPHONES) {
        return false;
    }
    output->codec = chip->codec;
    output->pin = node;
    output->is_speaker = device == DEVICE_SPEAKER;
    output->is_headphones = device == DEVICE_HEADPHONES;
    output->can_tell = (pin & PIN_PLUGGED) && !(board & BOARD_CANT_TELL) && BOARD_CONNECTION(board) != CONNECTION_INSIDE;
    return true;
}

static int start_group(const struct Chip* chip, struct HdaOutput* outputs, int most) {
    int count = 0;

    switch_on(chip, chip->group);
    for (uint32_t node = chip->first; node < chip->end && count < most; node++) {
        struct HdaOutput* output = &outputs[count];

        if (!read_pin(chip, node, output) || !connect(chip, node, 0)) {
            continue;
        }
        if (get(chip, node, PARAMETER_PIN) & PIN_AMPLIFIER) {
            ask(chip, node, LONG_COMMAND(SET_AMPLIFIER_POWER, 2));
        }
        chip->ask(hda_switch_output(output, true), &(uint32_t) { 0 });
        count++;
    }
    return count;
}

int hda_codec_start(uint8_t codec, HdaAsk ask_chip, struct HdaOutput* outputs, int most, uint32_t* id) {
    struct Chip chip = { .codec = codec, .end = 0xFF, .ask = ask_chip };
    uint32_t groups = get(&chip, 0, PARAMETER_NODES);
    int count = 0;

    *id = get(&chip, 0, PARAMETER_ID);
    for (uint32_t i = 0; i < (groups & 0xFF) && (groups >> 16 & 0xFF) + i < 0x80; i++) {
        uint8_t group = (groups >> 16 & 0xFF) + i;

        if ((get(&chip, group, PARAMETER_GROUP) & 0x7F) != GROUP_SOUND) {
            continue; // a modem
        }
        uint32_t nodes = get(&chip, group, PARAMETER_NODES);
        uint32_t end = (nodes >> 16 & 0xFF) + (nodes & 0xFF);
        chip.group = group;
        chip.first = nodes >> 16 & 0xFF;
        chip.end = end < 0x80 ? end : 0x80;
        count += start_group(&chip, outputs + count, most - count);
    }
    return count;
}

const char* hda_codec_maker(uint32_t id) {
    switch (id >> 16) {
        case 0x1002: return "AMD";
        case 0x1013: return "Cirrus Logic";
        case 0x1057: return "Motorola";
        case 0x1095: return "Silicon Image";
        case 0x10DE: return "NVIDIA";
        case 0x10EC: return "Realtek";
        case 0x1102: return "Creative";
        case 0x1106: return "VIA";
        case 0x111D: return "IDT";
        case 0x11D4: return "Analog Devices";
        case 0x13F6: return "C-Media";
        case 0x14F1: return "Conexant";
        case 0x15AD: return "VMware";
        case 0x1AF4: return "QEMU";
        case 0x8086: return "Intel";
        case 0x8384: return "SigmaTel";
        default: return "HDA";
    }
}

uint32_t hda_ask_plugged(const struct HdaOutput* output) {
    return make_command(output->codec, output->pin, LONG_COMMAND(GET_PLUGGED, 0));
}

uint32_t hda_switch_output(const struct HdaOutput* output, bool is_on) {
    uint32_t value = !is_on ? 0 : output->is_headphones ? PIN_ON | PIN_HEADPHONES : PIN_ON;

    return make_command(output->codec, output->pin, LONG_COMMAND(SET_PIN, value));
}
