// Tests for the mixer, for finding the way through a sound chip, and for reading WAV files.
// Runs on the computer that builds Folf-OS (see the Makefile).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/intf/hda.h"
#include "../src/intf/hda_codec.h"
#include "../src/intf/tasks.h"

// the same names with other types as in programs/lib/wave.h
bool sound_has_card();
void sound_start();
void sound_tick();
void sound_set_volume(uint32_t volume, bool is_muted);
int64_t sound_write(const int16_t* frames, uint64_t count);
uint32_t sound_queued();
void sound_end(bool keep);
bool sound_beep(uint32_t frequency, uint32_t milliseconds);
void sound_stop_beep();
void sound_forget();
#include "../programs/lib/wave.h"

#define CHECK(condition) do { if (!(condition)) { printf("%s:%d: FAILED: %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

// ---- The rest of the kernel ----

static uint64_t now = 0;
static struct Task programs[12];
static struct Task* current = &programs[0];

uint64_t timer_ms() { return now; }
void timer_rest() { now++; }
struct Task* tasks_current() { return current; }
void* memory_alloc(size_t size) { return malloc(size); }
bool interrupts_disable() { return true; }
void interrupts_enable() {}

// ---- A card that remembers what it played ----

static int16_t ring[HDA_BUFFER_FRAMES * 2];
static uint64_t card_played = 0;
static int goes_back = 0;
static int16_t heard[48000 * 2][2];
static uint32_t num_heard = 0;

bool hda_start() { return true; }
int16_t* hda_buffer() { return ring; }
uint32_t hda_position() { return (card_played - goes_back) % HDA_BUFFER_FRAMES; }
const char* hda_name() { return "Test 0001"; }
void hda_tick() {}
void hda_stop() {}

static void run(int ms) {
    for (int i = 0; i < ms; i++) {
        for (int k = 0; k < 48; k++, card_played++) {
            if (num_heard < 48000 * 2) {
                memcpy(heard[num_heard++], &ring[card_played % HDA_BUFFER_FRAMES * 2], 4);
            }
        }
        now++;
        sound_tick();
    }
}

static int16_t loudest() {
    int16_t most = 0;

    for (uint32_t i = 0; i < num_heard; i++) {
        most = abs(heard[i][0]) > most ? abs(heard[i][0]) : most;
    }
    return most;
}

static void test_mixer() {
    static int16_t frames[40000][2];

    for (int i = 0; i < 12; i++) {
        programs[i].id = 100 + i;
    }
    for (int i = 0; i < 40000; i++) {
        frames[i][0] = i % 20000 + 1;
        frames[i][1] = -(i % 20000) - 1;
    }
    sound_start();
    CHECK(sound_has_card());
    sound_set_volume(100, false);
    run(100);
    CHECK(loudest() == 0);

    // every frame exactly once and in order, over the end of both buffers
    num_heard = 0;
    int64_t done = 0;
    while (done < 40000) {
        done += sound_write(frames[done], 40000 - done < 5000 ? 40000 - done : 5000);
        run(7);
    }
    run(500);
    uint32_t first = 0;
    while (heard[first][0] == 0) {
        first++;
    }
    CHECK(first <= 48 * 50);
    CHECK(memcmp(heard[first], frames, sizeof(frames)) == 0);
    CHECK(heard[first + 40000][0] == 0 && sound_queued() == 0);

    // no more than fits
    CHECK(sound_write(frames[0], 40000) == 16384 && sound_write(frames[0], 1) == 0 && sound_queued() == 16384);
    sound_forget();
    CHECK(sound_queued() == 0);
    run(100);

    // two together, and too loud
    for (int i = 0; i < 4000; i++) {
        frames[i][0] = frames[i][1] = 1000;
    }
    current = &programs[1];
    CHECK(sound_write(frames[0], 4000) == 4000);
    current = &programs[2];
    CHECK(sound_write(frames[0], 4000) == 4000);
    num_heard = 0;
    run(150);
    CHECK(loudest() == 2000);
    for (int i = 0; i < 4000; i++) {
        frames[i][0] = 30000;
    }
    sound_write(frames[0], 4000);
    current = &programs[1];
    sound_write(frames[0], 4000);
    num_heard = 0;
    run(150);
    CHECK(loudest() == 32767);

    // volume
    sound_write(frames[0], 4000);
    sound_set_volume(50, false);
    num_heard = 0;
    run(150);
    CHECK(loudest() == 7500);
    sound_write(frames[0], 4000);
    sound_set_volume(100, true);
    run(50); // what was ready before is still heard
    num_heard = 0;
    run(100);
    CHECK(loudest() == 0);
    sound_set_volume(100, false);

    // the end of a program
    sound_write(frames[0], 4000);
    sound_end(true);
    CHECK(sound_queued() == 0); // it has nothing to do with it any more
    num_heard = 0;
    run(150);
    CHECK(loudest() == 30000);
    sound_write(frames[0], 16384);
    sound_end(false);
    run(50);
    num_heard = 0;
    run(300);
    CHECK(loudest() == 0);
    current = &programs[2];
    sound_end(true);
    current = &programs[0];
    sound_end(true);

    // only 8 at once, and their places are free again
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 9; i++) {
            current = &programs[i];
            CHECK(sound_write(frames[0], 100) == (i < 8 ? 100 : -1));
        }
        for (int i = 0; i < 9; i++) {
            current = &programs[i];
            sound_end(round != 1);
        }
        run(100);
    }

    // a place that is a bit too early, and a long time without a tick
    current = &programs[3];
    num_heard = 0;
    for (int i = 0; i < 20; i++) {
        sound_write(frames[0], 480);
        goes_back = i % 2 * 30;
        run(10);
    }
    goes_back = 0;
    uint32_t count = 0;
    run(100);
    for (uint32_t i = 0; i < num_heard; i++) {
        count += heard[i][0] == 30000;
    }
    CHECK(count == 20 * 480);
    card_played += 5000;
    sound_write(frames[0], 1000);
    num_heard = 0;
    run(100);
    CHECK(loudest() == 30000);
    sound_end(true);

    // beeps
    num_heard = 0;
    CHECK(sound_beep(1000, 100));
    run(300);
    int changes = 0;
    count = 0;
    for (uint32_t i = 1; i < num_heard; i++) {
        changes += heard[i][0] > 0 && heard[i - 1][0] < 0;
        count += heard[i][0] != 0;
    }
    CHECK(count == 4800 && changes >= 98 && changes <= 100);
    sound_beep(1000, 10000);
    run(100);
    sound_stop_beep();
    run(50);
    num_heard = 0;
    run(100);
    CHECK(loudest() == 0);
}

// ---- A chip like those in laptops ----

struct Node {
    uint32_t abilities;
    uint32_t pin;
    uint32_t board;
    uint32_t input_volume;
    uint32_t output_volume;
    int num_connections;
    uint8_t connections[8];

    // what it was told
    int chosen;
    uint32_t pin_control;
    uint32_t stream;
    uint32_t format;
    uint32_t amplifier;
    uint32_t power;
    uint32_t volume_out;
    uint32_t volume_in[16];
};

static struct Node nodes[0x30];
static int silent; // how many commands until it stops answering, or -1

#define CONVERTER 0x0000040D // with its own power and volume
#define MIXER 0x0020010B
#define CHOOSER 0x00300101
#define PIN 0x0040058D
#define DIGITAL 0x200

static void make_chip() {
    memset(nodes, 0, sizeof(nodes));
    for (int i = 0; i < 0x30; i++) {
        nodes[i].abilities = 0x00F00000; // nothing we know
        nodes[i].power = 0x33;
        nodes[i].chosen = -1;
    }
    nodes[0x02] = (struct Node) { .abilities = CONVERTER, .output_volume = 0x57 };
    nodes[0x03] = (struct Node) { .abilities = CONVERTER, .output_volume = 0x57 };
    nodes[0x06] = (struct Node) { .abilities = CONVERTER | DIGITAL };
    nodes[0x08] = (struct Node) { .abilities = 0x0010051B }; // for a microphone
    nodes[0x0B] = (struct Node) { .abilities = MIXER, .input_volume = 0x17, .num_connections = 2, .connections = { 0x18, 0x19 } };
    nodes[0x0C] = (struct Node) { .abilities = MIXER, .input_volume = 0x80000000, .num_connections = 2, .connections = { 0x0B, 0x02 } };
    nodes[0x0D] = (struct Node) { .abilities = MIXER, .input_volume = 0x80000000, .num_connections = 2, .connections = { 0x03, 0x0B } };
    nodes[0x14] = (struct Node) { .abilities = PIN, .pin = 0x00010014, .board = 0x90170110, .num_connections = 2, .connections = { 0x0C, 0x0D } }; // speaker
    nodes[0x18] = (struct Node) { .abilities = 0x0040048B, .pin = 0x3724, .board = 0x03A11820 }; // microphone
    nodes[0x19] = (struct Node) { .abilities = 0x0040048B, .pin = 0x3724, .board = 0x411111F0 };
    nodes[0x1A] = (struct Node) { .abilities = PIN, .pin = 0x3734, .board = 0x411111F0, .num_connections = 1, .connections = { 0x0C } }; // not connected
    nodes[0x1E] = (struct Node) { .abilities = PIN | DIGITAL, .pin = 0x10, .board = 0x01451130, .num_connections = 1, .connections = { 0x06 } };
    nodes[0x21] = (struct Node) { .abilities = PIN, .pin = 0x0001001C, .board = 0x0321101F, .num_connections = 2, .connections = { 0x0C, 0x0D } }; // headphones
    nodes[0x22] = (struct Node) { .abilities = CHOOSER, .num_connections = 1, .connections = { 0x22 } }; // in a circle
    nodes[0x23] = (struct Node) { .abilities = PIN, .pin = 0x10, .board = 0x01014010, .num_connections = 2, .connections = { 0x22, 0x02 } }; // line out
    silent = -1;
}

static bool ask(uint32_t command, uint32_t* answer) {
    uint32_t number = command >> 20 & 0xFF;
    uint32_t long_command = command >> 8 & 0xFFF;
    uint32_t value = command & 0xFF;
    struct Node* node = &nodes[number % 0x30];

    now++;
    *answer = 0;
    if (silent == 0) {
        return false;
    }
    silent -= silent > 0;
    CHECK(command >> 28 == 2 && number < 0x30);
    if ((command >> 16 & 15) == 2) {
        node->format = command & 0xFFFF;
    } else if ((command >> 16 & 15) == 3) {
        if (command & 0x8000) {
            node->volume_out = command & 0xFF;
        } else {
            node->volume_in[command >> 8 & 15] = command & 0xFF;
        }
    } else if (long_command == 0xF00) {
        switch (value) {
            case 0x00: *answer = 0x10EC0269; break;
            case 0x04: *answer = number == 0 ? 0x00010001 : 0x00020022; break; // group 1, and nodes 2 to 0x23
            case 0x05: *answer = 1; break;
            case 0x09: *answer = node->abilities; break;
            case 0x0C: *answer = node->pin; break;
            case 0x0D: *answer = node->input_volume; break;
            case 0x0E: *answer = node->num_connections; break;
            case 0x12: *answer = node->output_volume; break;
        }
    } else if (long_command == 0xF02) {
        for (int i = 0; i < 4 && value + i < 8; i++) {
            *answer |= (uint32_t) node->connections[value + i] << i * 8;
        }
    } else {
        switch (long_command) {
            case 0xF05: *answer = node->power; break;
            case 0xF1C: *answer = node->board; break;
            case 0x701: node->chosen = value; break;
            case 0x705: node->power = value | value << 4; break;
            case 0x706: node->stream = value; break;
            case 0x707: node->pin_control = value; break;
            case 0x70C: node->amplifier = value; break;
            default: CHECK(false);
        }
    }
    return true;
}

static void test_chip() {
    struct HdaOutput outputs[HDA_MOST_OUTPUTS];
    uint32_t id;
    uint32_t answer;

    make_chip();
    CHECK(hda_codec_start(2, ask, outputs, HDA_MOST_OUTPUTS, &id) == 3);
    CHECK(id == 0x10EC0269 && strcmp(hda_codec_maker(id), "Realtek") == 0);
    CHECK(outputs[0].pin == 0x14 && outputs[0].is_speaker && !outputs[0].can_tell && !outputs[0].is_headphones);
    CHECK(outputs[1].pin == 0x21 && outputs[1].is_headphones && outputs[1].can_tell && !outputs[1].is_speaker);
    CHECK(outputs[2].pin == 0x23 && !outputs[2].is_headphones && !outputs[2].is_speaker && !outputs[2].can_tell);

    // the way goes through the first mixer to converter 2, and its microphone stays quiet
    CHECK(nodes[0x02].stream == 0x10 && nodes[0x02].format == 0x0011 && nodes[0x02].volume_out == 0x57 && nodes[0x02].power == 0);
    CHECK(nodes[0x0C].volume_in[0] == 0x80 && nodes[0x0C].volume_in[1] == 0);
    CHECK(nodes[0x14].chosen == 0 && nodes[0x21].chosen == 0 && nodes[0x23].chosen == 1);
    CHECK(nodes[0x14].pin_control == 0x40 && nodes[0x21].pin_control == 0xC0 && nodes[0x23].pin_control == 0x40);
    CHECK(nodes[0x14].amplifier == 2 && nodes[0x21].amplifier == 2 && nodes[0x23].amplifier == 0);
    CHECK(nodes[0x1A].pin_control == 0 && nodes[0x1E].pin_control == 0 && nodes[0x18].pin_control == 0 && nodes[0x06].stream == 0);
    CHECK(hda_ask_plugged(&outputs[1]) == 0x221F0900);
    ask(hda_switch_output(&outputs[0], false), &answer);
    CHECK(nodes[0x14].pin_control == 0);

    // no room, no answers, and nonsense
    make_chip();
    CHECK(hda_codec_start(2, ask, outputs, 1, &id) == 1);
    for (int i = 0; i < 200; i++) {
        make_chip();
        silent = i;
        CHECK(hda_codec_start(2, ask, outputs, HDA_MOST_OUTPUTS, &id) <= 3);
    }
    for (int i = 0; i < 2000; i++) {
        make_chip();
        srand(i);
        for (int k = 0; k < 6; k++) {
            struct Node* node = &nodes[2 + rand() % 0x22];
            node->num_connections = rand() % 9;
            node->connections[rand() % 8] = rand() % 0x30 | (rand() % 4 == 0 ? 0x80 : 0);
            node->abilities ^= 1u << rand() % 24;
        }
        CHECK(hda_codec_start(2, ask, outputs, HDA_MOST_OUTPUTS, &id) <= HDA_MOST_OUTPUTS);
    }
}

// ---- WAV files ----

static uint8_t file[200000];
static size_t file_size;
static size_t file_place;
static struct Wave wave;
static struct SoundFrame sound[100000];

int file_open(const char* path) { file_place = 0; return strcmp(path, "none") == 0 ? -1 : 3; }
int file_close(int number) { return number - 3; }
const char* problem_name(int64_t problem) { return problem == -1 ? "it isn't there any more" : "?"; }
int64_t file_read(int number, void* data, size_t size) {
    size_t length = file_size - file_place;

    CHECK(number == 3);
    length = length < size ? length : size;
    length = length > 7001 ? 7001 : length; // not always everything
    memcpy(data, file + file_place, length);
    file_place += length;
    return length;
}

static void put(const void* data, size_t size) {
    memcpy(file + file_size, data, size);
    file_size += size;
}

static void put_number(uint32_t number, int size) {
    put(&number, size);
}

static void make_file(uint32_t kind, uint32_t rate, uint32_t channels, uint32_t bits, uint32_t size) {
    file_size = 0;
    put("RIFF", 4); put_number(size + 46, 4); put("WAVE", 4);
    put("LIST", 4); put_number(3, 4); put("abc\0", 4); // something else first, with a byte to skip
    put("fmt ", 4); put_number(kind == 0xFFFE ? 40 : 16, 4);
    put_number(kind, 2); put_number(channels, 2); put_number(rate, 4); put_number(rate * channels * bits / 8, 4);
    put_number(channels * bits / 8, 2); put_number(bits, 2);
    if (kind == 0xFFFE) {
        put_number(22, 2); put_number(bits, 2); put_number(3, 4); put_number(1, 2); put("              ", 14);
    }
    put("data", 4); put_number(size, 4);
}

static size_t read_all() {
    size_t done = 0;
    size_t count;

    CHECK(wave_open(&wave, "a.wav") == NULL);
    while ((count = wave_read(&wave, sound + done, 777)) > 0) {
        done += count;
    }
    CHECK(wave_read(&wave, sound + done, 10) == 0);
    wave_close(&wave);
    return done;
}

static void test_wave() {
    CHECK(wave_is_name("a.wav") && wave_is_name("My Song.WAV") && !wave_is_name("wav") && !wave_is_name("a.wave") && !wave_is_name("awav"));

    make_file(1, 48000, 2, 16, 20000 * 4);
    for (int i = 0; i < 20000; i++) {
        put_number(i, 2); put_number(-i, 2);
    }
    CHECK(read_all() == 20000 && wave.frames == 20000);
    for (int i = 0; i < 20000; i++) {
        CHECK(sound[i].left == i && sound[i].right == -i);
    }

    // one channel, and half the rate
    make_file(0xFFFE, 24000, 1, 16, 1000 * 2);
    for (int i = 0; i < 1000; i++) {
        put_number(i * 10, 2);
    }
    size_t count = read_all();
    CHECK(count >= 1998 && count <= 2000 && wave.frames == 2000);
    for (size_t i = 0; i < 1998; i++) {
        CHECK(sound[i].left == (int) i * 5 && sound[i].right == sound[i].left);
    }

    // the one of CDs
    make_file(1, 44100, 2, 16, 44100 * 4);
    for (int i = 0; i < 44100; i++) {
        put_number(i / 2, 2); put_number(7, 2);
    }
    count = read_all();
    CHECK(count >= 47998 && count <= 48000 && sound[24000].left >= 11024 && sound[24000].left <= 11026 && sound[24000].right == 7);

    // other sizes of numbers
    make_file(1, 48000, 1, 8, 3); put("\x00\x80\xFF\0", 4);
    CHECK(read_all() == 3 && sound[0].left == -32768 && sound[1].left == 0 && sound[2].left == 32512);
    make_file(1, 48000, 1, 24, 6); put("\xFF\x34\x12\x00\x00\x80", 6);
    CHECK(read_all() == 2 && sound[0].left == 0x1234 && sound[1].left == -32768);
    make_file(1, 48000, 1, 32, 4); put("\xFF\xFF\x34\x12", 4);
    CHECK(read_all() == 1 && sound[0].left == 0x1234);
    float floats[] = { 0.5f, -2, 9, 0.0f / 0.0f, -0.25f };
    make_file(3, 48000, 1, 32, sizeof(floats)); put(floats, sizeof(floats));
    CHECK(read_all() == 5 && sound[0].left == 16383 && sound[1].left == -32768 && sound[2].left == 32767 && sound[3].left == 0 && sound[4].left == -8191);

    // nothing in it, or less than it says
    make_file(1, 48000, 2, 16, 0);
    CHECK(read_all() == 0);
    make_file(1, 48000, 2, 16, 4000); put("\1\0\2\0\3\0\4\0\5", 9);
    CHECK(read_all() == 2 && sound[1].left == 3);

    // what it can't do
    CHECK(strcmp(wave_open(&wave, "none"), "it isn't there any more") == 0);
    make_file(2, 48000, 2, 4, 100); CHECK(wave_open(&wave, "a.wav") != NULL);
    make_file(1, 0, 2, 16, 100); CHECK(wave_open(&wave, "a.wav") != NULL);
    make_file(1, 48000, 0, 16, 100); CHECK(wave_open(&wave, "a.wav") != NULL);
    make_file(1, 48000, 2, 12, 100); CHECK(wave_open(&wave, "a.wav") != NULL);
    for (int i = 0; i < 3000; i++) {
        srand(i);
        make_file(i % 3 + 1, 44100, 2, 16, 4000);
        file_size += 4000;
        for (int k = 0; k < 4; k++) {
            file[rand() % 70] = rand();
        }
        file_size = i % 5 == 0 ? rand() % file_size : file_size;
        if (wave_open(&wave, "a.wav") == NULL) {
            for (int k = 0; k < 50 && wave_read(&wave, sound, 1000) > 0; k++) {
            }
        }
    }
}

int main() {
    test_mixer();
    test_chip();
    test_wave();
    printf("All sound tests passed\n");
    return 0;
}
