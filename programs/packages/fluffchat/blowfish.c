#include "blowfish.h"

#define ROUNDS 16
#define NUM_KEYS (ROUNDS + 2)
#define NUM_BOXES 4
#define BOX_SIZE 256

static const uint32_t pi[NUM_KEYS + NUM_BOXES * BOX_SIZE] = {
#include "pi.h"
};

// The keys of the rounds, and then the boxes. They are filled as one list.
static uint32_t state[NUM_KEYS + NUM_BOXES * BOX_SIZE];

static uint32_t mix(uint32_t half) {
    const uint32_t* boxes = state + NUM_KEYS;

    return ((boxes[half >> 24] + boxes[BOX_SIZE + (half >> 16 & 0xFF)])
        ^ boxes[2 * BOX_SIZE + (half >> 8 & 0xFF)]) + boxes[3 * BOX_SIZE + (half & 0xFF)];
}

// Decrypting is the same with the keys in the other order.
static void run(uint32_t* left, uint32_t* right, bool is_backwards) {
    for (int i = 0; i < ROUNDS; i++) {
        uint32_t old = *left ^ state[is_backwards ? NUM_KEYS - 1 - i : i];

        *left = *right ^ mix(old);
        *right = old;
    }
    uint32_t old = *left;
    *left = *right ^ state[is_backwards ? 0 : NUM_KEYS - 1];
    *right = old ^ state[is_backwards ? 1 : NUM_KEYS - 2];
}

void blowfish_start(const void* key, size_t size) {
    const uint8_t* bytes = key;
    uint32_t left = 0;
    uint32_t right = 0;
    size_t place = 0;

    memcpy(state, pi, sizeof(state));
    for (int i = 0; i < NUM_KEYS; i++) {
        uint32_t word = 0;

        for (int j = 0; j < 4; j++) {
            word = word << 8 | bytes[place];
            place = (place + 1) % size;
        }
        state[i] ^= word;
    }
    for (size_t i = 0; i < sizeof(state) / sizeof(state[0]); i += 2) {
        run(&left, &right, false);
        state[i] = left;
        state[i + 1] = right;
    }
}

static uint32_t read_word(const uint8_t* from) {
    return (uint32_t) from[0] << 24 | (uint32_t) from[1] << 16 | (uint32_t) from[2] << 8 | from[3];
}

static void write_word(uint8_t* to, uint32_t word) {
    for (int i = 0; i < 4; i++) {
        to[i] = word >> (24 - 8 * i);
    }
}

static void run_block(uint8_t* to, const uint8_t* from, bool is_backwards) {
    uint32_t left = read_word(from);
    uint32_t right = read_word(from + 4);

    run(&left, &right, is_backwards);
    write_word(to, left);
    write_word(to + 4, right);
}

void blowfish_encrypt(uint8_t to[BLOWFISH_BLOCK], const uint8_t from[BLOWFISH_BLOCK]) {
    run_block(to, from, false);
}

void blowfish_decrypt(uint8_t to[BLOWFISH_BLOCK], const uint8_t from[BLOWFISH_BLOCK]) {
    run_block(to, from, true);
}
