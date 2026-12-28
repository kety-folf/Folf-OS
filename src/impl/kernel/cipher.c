#include "cipher.h"
#include "string.h"

// Every byte of a download goes through this.
#pragma GCC optimize("O2")

typedef unsigned __int128 uint128_t;

static uint32_t read32(const uint8_t* data) {
    return data[0] | data[1] << 8 | data[2] << 16 | (uint32_t) data[3] << 24;
}

static uint64_t read64(const uint8_t* data) {
    return read32(data) | (uint64_t) read32(data + 4) << 32;
}

static void write64(uint8_t* data, uint64_t value) {
    for (int i = 0; i < 8; i++) {
        data[i] = value >> (8 * i);
    }
}

// ---- ChaCha20: makes a stream of random-looking bytes from the key ----

static inline uint32_t rotate(uint32_t value, int bits) {
    return value << bits | value >> (32 - bits);
}

static inline void mix(uint32_t s[16], int a, int b, int c, int d) {
    s[a] += s[b];
    s[d] = rotate(s[d] ^ s[a], 16);
    s[c] += s[d];
    s[b] = rotate(s[b] ^ s[c], 12);
    s[a] += s[b];
    s[d] = rotate(s[d] ^ s[a], 8);
    s[c] += s[d];
    s[b] = rotate(s[b] ^ s[c], 7);
}

static void make_block(const uint8_t key[CIPHER_KEY_SIZE], const uint8_t nonce[CIPHER_NONCE_SIZE], uint32_t number, uint8_t block[64]) {
    uint32_t start[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 };
    uint32_t s[16];

    for (int i = 0; i < 8; i++) {
        start[4 + i] = read32(key + 4 * i);
    }
    start[12] = number;
    for (int i = 0; i < 3; i++) {
        start[13 + i] = read32(nonce + 4 * i);
    }

    memcpy(s, start, sizeof(s));
    for (int i = 0; i < 10; i++) {
        mix(s, 0, 4, 8, 12);
        mix(s, 1, 5, 9, 13);
        mix(s, 2, 6, 10, 14);
        mix(s, 3, 7, 11, 15);
        mix(s, 0, 5, 10, 15);
        mix(s, 1, 6, 11, 12);
        mix(s, 2, 7, 8, 13);
        mix(s, 3, 4, 9, 14);
    }

    for (int i = 0; i < 64; i++) {
        block[i] = (s[i / 4] + start[i / 4]) >> (8 * (i % 4));
    }
}

// Doing this twice gives the original back.
static void apply_stream(const uint8_t key[CIPHER_KEY_SIZE], const uint8_t nonce[CIPHER_NONCE_SIZE], uint8_t* data, uint32_t size) {
    uint8_t block[64];

    for (uint32_t i = 0; i < size; i++) {
        if (i % 64 == 0) {
            make_block(key, nonce, 1 + i / 64, block); // block 0 is for the tag
        }
        data[i] ^= block[i % 64];
    }
}

// ---- Poly1305: a checksum that nobody can make without the key ----
// The message is one huge number, calculated modulo 2^130 - 5.

struct Tag {
    uint64_t r[2];
    uint64_t s[2];
    uint64_t h[3]; // the result so far, smallest part first
};

static void add_to_result(struct Tag* tag, uint64_t low, uint64_t high) {
    uint128_t sum = (uint128_t) tag->h[0] + low;

    tag->h[0] = sum;
    sum = (uint128_t) tag->h[1] + high + (sum >> 64);
    tag->h[1] = sum;
    tag->h[2] += sum >> 64;
}

// Add data, with zeros at the end to make it a multiple of 16 bytes.
static void add_to_tag(struct Tag* tag, const uint8_t* data, uint32_t size) {
    for (uint32_t i = 0; i < size; i += 16) {
        uint8_t block[16] = { 0 };

        memcpy(block, data + i, size - i < 16 ? size - i : 16);
        add_to_result(tag, read64(block), read64(block + 8));
        tag->h[2]++;

        // multiply by r
        uint128_t a = (uint128_t) tag->h[0] * tag->r[0];
        uint128_t b = (uint128_t) tag->h[0] * tag->r[1] + (uint128_t) tag->h[1] * tag->r[0] + (a >> 64);
        uint128_t c = (uint128_t) tag->h[1] * tag->r[1] + tag->h[2] * tag->r[0] + (b >> 64);
        uint64_t d = tag->h[2] * tag->r[1] + (uint64_t) (c >> 64);

        // What is above 130 bits counts 5 times: 4 times and once more.
        uint64_t low = (uint64_t) c & ~3ull;
        tag->h[0] = a;
        tag->h[1] = b;
        tag->h[2] = (uint64_t) c & 3;
        add_to_result(tag, low, d);
        add_to_result(tag, low >> 2 | d << 62, d >> 2);
    }
}

static void make_tag(const uint8_t key[CIPHER_KEY_SIZE], const uint8_t nonce[CIPHER_NONCE_SIZE],
    const uint8_t* header, uint32_t header_size, const uint8_t* data, uint32_t size, uint8_t result[CIPHER_TAG_SIZE]) {
    struct Tag tag = { 0 };
    uint8_t block[64];
    uint8_t sizes[16];

    make_block(key, nonce, 0, block);
    tag.r[0] = read64(block) & 0x0FFFFFFC0FFFFFFF;
    tag.r[1] = read64(block + 8) & 0x0FFFFFFC0FFFFFFC;
    tag.s[0] = read64(block + 16);
    tag.s[1] = read64(block + 24);

    write64(sizes, header_size);
    write64(sizes + 8, size);
    add_to_tag(&tag, header, header_size);
    add_to_tag(&tag, data, size);
    add_to_tag(&tag, sizes, sizeof(sizes));

    // subtract 2^130 - 5 if the result is at least that
    struct Tag less = tag;
    add_to_result(&less, 5, 0);
    uint64_t use_less = -(less.h[2] >> 2 & 1); // all ones or all zeros
    tag.h[0] = (tag.h[0] & ~use_less) | (less.h[0] & use_less);
    tag.h[1] = (tag.h[1] & ~use_less) | (less.h[1] & use_less);

    add_to_result(&tag, tag.s[0], tag.s[1]);
    write64(result, tag.h[0]);
    write64(result + 8, tag.h[1]);
}

// ---- Together ----

bool cipher_is_same(const uint8_t* a, const uint8_t* b, uint32_t size) {
    uint8_t difference = 0;

    for (uint32_t i = 0; i < size; i++) {
        difference |= a[i] ^ b[i];
    }
    return difference == 0;
}

void cipher_lock(const uint8_t key[CIPHER_KEY_SIZE], const uint8_t nonce[CIPHER_NONCE_SIZE],
    const uint8_t* header, uint32_t header_size, uint8_t* data, uint32_t size, uint8_t tag[CIPHER_TAG_SIZE]) {
    apply_stream(key, nonce, data, size);
    make_tag(key, nonce, header, header_size, data, size, tag);
}

bool cipher_unlock(const uint8_t key[CIPHER_KEY_SIZE], const uint8_t nonce[CIPHER_NONCE_SIZE],
    const uint8_t* header, uint32_t header_size, uint8_t* data, uint32_t size, const uint8_t tag[CIPHER_TAG_SIZE]) {
    uint8_t right_tag[CIPHER_TAG_SIZE];

    make_tag(key, nonce, header, header_size, data, size, right_tag);
    if (!cipher_is_same(tag, right_tag, CIPHER_TAG_SIZE)) {
        return false;
    }
    apply_stream(key, nonce, data, size);
    return true;
}
