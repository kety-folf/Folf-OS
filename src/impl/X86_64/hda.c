#include "hda.h"
#include "hda_codec.h"
#include "pages.h"
#include "paging.h"
#include "pci.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

#define CLASS_SOUND 0x04
#define SUBCLASS_HDA 0x03
#define SUBCLASS_OTHER 0x01 // newer ones of Intel, which work like the rest
#define VENDOR_AMD_OLD 0x1002
#define VENDOR_AMD 0x1022
#define VENDOR_NVIDIA 0x10DE
#define VENDOR_INTEL 0x8086
#define CARD_SIZE 0x4000

// The controls of the card, and their sizes in bits
#define ABILITIES 0x00 // 16
#define VERSION 0x03 // 8
#define CONTROL 0x08 // 32
#define CHIPS 0x0E // 16, a bit for each
#define INTERRUPTS 0x20 // 32
#define COMMANDS_LOW 0x40 // 32
#define COMMANDS_HIGH 0x44 // 32
#define COMMANDS_WRITE 0x48 // 16
#define COMMANDS_READ 0x4A // 16
#define COMMANDS_CONTROL 0x4C // 8
#define COMMANDS_SIZE 0x4E // 8
#define ANSWERS_LOW 0x50 // 32
#define ANSWERS_HIGH 0x54 // 32
#define ANSWERS_WRITE 0x58 // 16
#define ANSWERS_COUNT 0x5A // 16
#define ANSWERS_CONTROL 0x5C // 8
#define ANSWERS_STATUS 0x5D // 8
#define ANSWERS_SIZE 0x5E // 8
#define STREAMS 0x80 // each has 32 bytes:
#define STREAM_CONTROL 0x00 // 8
#define STREAM_NUMBER 0x02 // 8
#define STREAM_STATUS 0x03 // 8
#define STREAM_POSITION 0x04 // 32
#define STREAM_LENGTH 0x08 // 32
#define STREAM_LAST_PART 0x0C // 16
#define STREAM_FORMAT 0x12 // 16
#define STREAM_PARTS_LOW 0x18 // 32
#define STREAM_PARTS_HIGH 0x1C // 32

#define CONTROL_ON 1
#define RUN 2 // for commands, answers and streams
#define ANSWERS_TELL 1
#define POINTER_RESET 0x8000
#define STREAM_RESET 1
#define NUMBER_IS_OUTPUT (1 << 3) // for streams that can do both

#define TIME_RESET 100 // ms
#define TIME_ANSWER 50
#define TIME_BETWEEN_LOOKS 300 // at the sockets
#define MOST_CHIPS 15
#define NUM_PARTS 4
#define FRAME_SIZE 4
#define BUFFER_SIZE (HDA_BUFFER_FRAMES * FRAME_SIZE)

struct Part {
    uint64_t address;
    uint32_t size;
    uint32_t tells;
};

// What the card reads and writes, in one page
struct Shared {
    volatile uint32_t commands[256];
    volatile struct Part parts[NUM_PARTS];
    uint8_t space[1024 - NUM_PARTS * sizeof(struct Part)];
    volatile uint32_t answers[256][2];
};

static volatile uint8_t* card = NULL;
static volatile uint8_t* stream;
static struct Shared* shared = NULL;
static int16_t* buffer = NULL;
static uint32_t num_commands;
static uint32_t num_answers;
static uint32_t last_answer;
static bool is_running = false;
static char name[40];

static struct HdaOutput outputs[HDA_MOST_OUTPUTS];
static int num_outputs;
static bool is_plugged[HDA_MOST_OUTPUTS];

static void write8(volatile uint8_t* place, uint8_t value) {
    *place = value;
}

static void write16(volatile uint8_t* place, uint16_t value) {
    *(volatile uint16_t*) place = value;
}

static void write32(volatile uint8_t* place, uint32_t value) {
    *(volatile uint32_t*) place = value;
}

static uint16_t read16(const volatile uint8_t* place) {
    return *(const volatile uint16_t*) place;
}

static uint32_t read32(const volatile uint8_t* place) {
    return *(const volatile uint32_t*) place;
}

static void rest(uint32_t ms) {
    uint64_t start = timer_ms();

    while (timer_ms() - start <= ms) {
        timer_rest();
    }
}

// ---- Talking to the chips ----

static void send(uint32_t command) {
    uint32_t place = (read16(card + COMMANDS_WRITE) + 1) % num_commands;

    shared->commands[place] = command;
    __asm__ volatile ("" : : : "memory");
    write16(card + COMMANDS_WRITE, place);
}

// False if there is none yet.
static bool receive(uint32_t* answer) {
    if (read16(card + ANSWERS_WRITE) % num_answers == last_answer) {
        return false;
    }
    last_answer = (last_answer + 1) % num_answers;
    *answer = shared->answers[last_answer][0];
    write8(card + ANSWERS_STATUS, 5); // seen
    return true;
}

// Only while starting. Later, hda_tick does it without waiting.
static bool ask(uint32_t command, uint32_t* answer) {
    uint64_t start = timer_ms();
    uint32_t old;

    while (receive(&old)) { // one that came too late
    }
    send(command);
    while (!receive(answer)) {
        if (timer_ms() - start > TIME_ANSWER) {
            return false;
        }
        __asm__ volatile ("pause");
    }
    return true;
}

// The biggest size that the card can do. Returns the number of entries.
static uint32_t choose_size(uint32_t place) {
    uint8_t sizes = card[place] >> 4;
    uint8_t size = sizes & 4 ? 2 : sizes & 2 ? 1 : 0;

    write8(card + place, size);
    return size == 2 ? 256 : size == 1 ? 16 : 2;
}

static void wait_for16(uint32_t place, uint16_t bits, uint16_t wanted) {
    uint64_t start = timer_ms();

    while ((read16(card + place) & bits) != wanted && timer_ms() - start < 3) { // some never say it
        __asm__ volatile ("pause");
    }
}

static void start_commands() {
    uint64_t commands = (uint64_t) shared->commands;
    uint64_t answers = (uint64_t) shared->answers;

    write8(card + COMMANDS_CONTROL, 0);
    write8(card + ANSWERS_CONTROL, 0);
    num_commands = choose_size(COMMANDS_SIZE);
    num_answers = choose_size(ANSWERS_SIZE);
    last_answer = 0;
    write32(card + COMMANDS_LOW, commands);
    write32(card + COMMANDS_HIGH, commands >> 32);
    write32(card + ANSWERS_LOW, answers);
    write32(card + ANSWERS_HIGH, answers >> 32);
    write16(card + COMMANDS_WRITE, 0);
    write16(card + COMMANDS_READ, POINTER_RESET);
    wait_for16(COMMANDS_READ, POINTER_RESET, POINTER_RESET);
    write16(card + COMMANDS_READ, 0);
    wait_for16(COMMANDS_READ, POINTER_RESET, 0);
    write16(card + ANSWERS_WRITE, POINTER_RESET);
    write16(card + ANSWERS_COUNT, 1);
    write8(card + COMMANDS_CONTROL, RUN);
    write8(card + ANSWERS_CONTROL, RUN | ANSWERS_TELL); // no interrupt comes, as they are all off
}

// ---- Starting ----

static bool wait_for_control(uint32_t wanted) {
    uint64_t start = timer_ms();

    while ((read32(card + CONTROL) & CONTROL_ON) != wanted) {
        if (timer_ms() - start > TIME_RESET) {
            return false;
        }
        timer_rest();
    }
    return true;
}

static bool reset_card() {
    write32(card + CONTROL, read32(card + CONTROL) & ~(uint32_t) CONTROL_ON);
    if (!wait_for_control(0)) {
        return false;
    }
    rest(1);
    write32(card + CONTROL, CONTROL_ON);
    if (!wait_for_control(CONTROL_ON)) {
        return false;
    }
    rest(5); // the chips say that they are there
    write32(card + INTERRUPTS, 0);
    return true;
}

// Without this, some cards read old numbers from memory instead of what the processor just wrote.
static void share_caches(const struct PciDevice* device) {
    if (device->vendor == VENDOR_AMD || device->vendor == VENDOR_AMD_OLD) {
        pci_write(device, 0x40, (pci_read(device, 0x40) & ~(7u << 16)) | 2u << 16);
    } else if (device->vendor == VENDOR_NVIDIA) {
        pci_write(device, 0x4C, (pci_read(device, 0x4C) & ~(15u << 16)) | 15u << 16);
    } else if (device->vendor == VENDOR_INTEL) {
        pci_write(device, 0x44, pci_read(device, 0x44) & ~7u); // no special treatment
        pci_write(device, 0x78, pci_read(device, 0x78) & 0xFFFFu & ~(1u << 11)); // the top half is a status
    }
}

static bool start_stream() {
    uint16_t abilities = read16(card + ABILITIES);
    uint32_t inputs = abilities >> 8 & 15;
    bool has_outputs = abilities >> 12 != 0;
    uint64_t start = timer_ms();

    if (!has_outputs && (abilities >> 3 & 31) == 0) {
        return false;
    }
    stream = card + STREAMS + inputs * 32;
    write8(stream + STREAM_CONTROL, 0);
    write8(stream + STREAM_CONTROL, STREAM_RESET);
    while (!(stream[STREAM_CONTROL] & STREAM_RESET) && timer_ms() - start < 5) {
        __asm__ volatile ("pause");
    }
    write8(stream + STREAM_CONTROL, 0);
    while ((stream[STREAM_CONTROL] & STREAM_RESET) && timer_ms() - start < 10) {
        __asm__ volatile ("pause");
    }

    for (int i = 0; i < NUM_PARTS; i++) {
        shared->parts[i].address = (uint64_t) buffer + i * (BUFFER_SIZE / NUM_PARTS);
        shared->parts[i].size = BUFFER_SIZE / NUM_PARTS;
        shared->parts[i].tells = 0;
    }
    write8(stream + STREAM_NUMBER, HDA_STREAM << 4 | (has_outputs ? 0 : NUMBER_IS_OUTPUT));
    write32(stream + STREAM_LENGTH, BUFFER_SIZE);
    write16(stream + STREAM_LAST_PART, NUM_PARTS - 1);
    write16(stream + STREAM_FORMAT, HDA_FORMAT);
    write32(stream + STREAM_PARTS_LOW, (uint64_t) shared->parts);
    write32(stream + STREAM_PARTS_HIGH, (uint64_t) shared->parts >> 32);
    return true;
}

static void make_name(uint32_t id) {
    static const char digits[] = "0123456789ABCDEF";
    const char* maker = hda_codec_maker(id);
    size_t length = strlen(maker);

    memcpy(name, maker, length);
    name[length++] = ' ';
    for (int i = 12; i >= 0; i -= 4) {
        name[length++] = digits[id >> i & 15];
    }
    name[length] = '\0';
}

static bool start_card(const struct PciDevice* device) {
    uint64_t address = pci_memory_address(device, 0);

    if (address == 0 || !paging_add_device(address, CARD_SIZE)) {
        return false;
    }
    pci_enable(device);
    share_caches(device);
    card = (volatile uint8_t*) address;
    if (card[VERSION] != 1 || !reset_card()) {
        return false;
    }

    uint16_t chips = read16(card + CHIPS);
    start_commands();
    num_outputs = 0;
    for (int i = 0; i < MOST_CHIPS; i++) {
        uint32_t id;

        if (!(chips & 1 << i)) {
            continue;
        }
        int count = hda_codec_start(i, ask, outputs + num_outputs, HDA_MOST_OUTPUTS - num_outputs, &id);
        if (count > 0 && num_outputs == 0) {
            make_name(id);
        }
        num_outputs += count;
    }
    if (num_outputs > 0 && start_stream()) {
        return true;
    }
    write32(card + CONTROL, 0); // for a screen with HDMI, or nothing is connected
    wait_for_control(0);
    return false;
}

static bool is_ours(const struct PciDevice* device) {
    return device->class_code == CLASS_SOUND
        && (device->subclass == SUBCLASS_HDA || (device->subclass == SUBCLASS_OTHER && device->vendor == VENDOR_INTEL));
}

bool hda_start() {
    struct PciDevice device;
    uint32_t position = 0;

    while (pci_next(&position, &device)) {
        if (!is_ours(&device)) {
            continue;
        }
        if (shared == NULL) {
            shared = pages_alloc_low(1); // some cards can't reach more
            buffer = pages_alloc_low(BUFFER_SIZE / PAGE_SIZE);
        }
        if (shared == NULL || buffer == NULL) {
            break;
        }
        memset(shared, 0, sizeof(*shared));
        memset(buffer, 0, BUFFER_SIZE);
        if (start_card(&device)) {
            write8(stream + STREAM_CONTROL, RUN);
            is_running = true;
            return true;
        }
    }

    if (shared != NULL) {
        pages_free(shared, 1);
    }
    if (buffer != NULL) {
        pages_free(buffer, BUFFER_SIZE / PAGE_SIZE);
    }
    shared = NULL;
    buffer = NULL;
    return false;
}

int16_t* hda_buffer() {
    return buffer;
}

uint32_t hda_position() {
    return read32(stream + STREAM_POSITION) / FRAME_SIZE % HDA_BUFFER_FRAMES;
}

const char* hda_name() {
    return name;
}

void hda_stop() {
    if (is_running) {
        is_running = false;
        write8(stream + STREAM_CONTROL, 0);
    }
}

// ---- Headphones ----

// Do one step at each tick, as chips need a moment to answer.
void hda_tick() {
    static uint64_t next_look = 0;
    static uint64_t asked_at;
    static bool are_speakers_on = true;
    static bool is_waiting = false;
    static int current = HDA_MOST_OUTPUTS;
    uint32_t answer;

    if (!is_running || timer_ms() < next_look) {
        return;
    }
    if (is_waiting) {
        if (receive(&answer)) {
            is_plugged[current++] = answer & HDA_PLUGGED;
        } else if (timer_ms() > asked_at + TIME_ANSWER) {
            current = num_outputs; // try again later
        } else {
            return;
        }
        is_waiting = false;
    } else {
        while (receive(&answer)) { // those of switching the speakers, or too late
        }
        current = 0;
    }

    while (current < num_outputs && !(outputs[current].is_headphones && outputs[current].can_tell)) {
        current++;
    }
    if (current < num_outputs) {
        send(hda_ask_plugged(&outputs[current]));
        asked_at = timer_ms();
        is_waiting = true;
        return;
    }

    bool has_headphones = false;
    for (int i = 0; i < num_outputs; i++) {
        has_headphones |= is_plugged[i];
    }
    if (are_speakers_on == has_headphones) {
        are_speakers_on = !has_headphones;
        for (int i = 0; i < num_outputs; i++) {
            if (outputs[i].is_speaker) {
                send(hda_switch_output(&outputs[i], are_speakers_on));
            }
        }
    }
    next_look = timer_ms() + TIME_BETWEEN_LOOKS;
}
