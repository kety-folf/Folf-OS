#include "sha256.h"
#include "string.h"

#define BLOCK_SIZE 64

// The rest of the kernel isn't optimized, but here speed matters: the faster
// this is, the more rounds a password can have.
#pragma GCC optimize("O2")

static const uint32_t start_state[8] = {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};

static const uint32_t constants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static inline uint32_t rotate(uint32_t value, int bits) {
    return value >> bits | value << (32 - bits);
}

// Mix one block into the state.
static void add_block(uint32_t state[8], const uint8_t block[BLOCK_SIZE]) {
    uint32_t w[64];
    uint32_t s[8];

    for (int i = 0; i < 16; i++) {
        w[i] = (uint32_t) block[4 * i] << 24 | block[4 * i + 1] << 16 | block[4 * i + 2] << 8 | block[4 * i + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t a = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ w[i - 15] >> 3;
        uint32_t b = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ w[i - 2] >> 10;
        w[i] = w[i - 16] + a + w[i - 7] + b;
    }

    memcpy(s, state, sizeof(s));
    for (int i = 0; i < 64; i++) {
        uint32_t a = rotate(s[4], 6) ^ rotate(s[4], 11) ^ rotate(s[4], 25);
        uint32_t b = rotate(s[0], 2) ^ rotate(s[0], 13) ^ rotate(s[0], 22);
        uint32_t first = s[7] + a + ((s[4] & s[5]) ^ (~s[4] & s[6])) + constants[i] + w[i];
        uint32_t second = b + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));

        s[7] = s[6];
        s[6] = s[5];
        s[5] = s[4];
        s[4] = s[3] + first;
        s[3] = s[2];
        s[2] = s[1];
        s[1] = s[0];
        s[0] = first + second;
    }
    for (int i = 0; i < 8; i++) {
        state[i] += s[i];
    }
}

// Add the last data and get the result. Size_before was already added, and
// must be a multiple of a block.
static void finish(uint32_t state[8], size_t size_before, const uint8_t* data, size_t size, uint8_t hash[SHA256_SIZE]) {
    uint8_t block[BLOCK_SIZE] = { 0 };
    uint64_t bits = (uint64_t) (size_before + size) * 8;

    for (; size >= BLOCK_SIZE; size -= BLOCK_SIZE) {
        add_block(state, data);
        data += BLOCK_SIZE;
    }

    memcpy(block, data, size);
    block[size] = 0x80;
    if (size >= BLOCK_SIZE - 8) {
        add_block(state, block);
        memset(block, 0, sizeof(block));
    }
    for (int i = 0; i < 8; i++) {
        block[BLOCK_SIZE - 1 - i] = bits >> (8 * i);
    }
    add_block(state, block);

    for (int i = 0; i < SHA256_SIZE; i++) {
        hash[i] = state[i / 4] >> (24 - 8 * (i % 4));
    }
}

void sha256(const void* data, size_t size, uint8_t hash[SHA256_SIZE]) {
    uint32_t state[8];

    memcpy(state, start_state, sizeof(state));
    finish(state, 0, data, size, hash);
}

void sha256_start(struct Sha256* sha) {
    memcpy(sha->state, start_state, sizeof(sha->state));
    sha->size = 0;
}

void sha256_add(struct Sha256* sha, const void* data, size_t size) {
    const uint8_t* bytes = data;

    while (size > 0) {
        size_t used = sha->size % BLOCK_SIZE;
        size_t length = size < BLOCK_SIZE - used ? size : BLOCK_SIZE - used;

        memcpy(sha->block + used, bytes, length);
        sha->size += length;
        bytes += length;
        size -= length;
        if (used + length == BLOCK_SIZE) {
            add_block(sha->state, sha->block);
        }
    }
}

void sha256_finish(const struct Sha256* sha, uint8_t hash[SHA256_SIZE]) {
    uint32_t state[8];
    size_t used = sha->size % BLOCK_SIZE;

    memcpy(state, sha->state, sizeof(state));
    finish(state, sha->size - used, sha->block, used, hash);
}

// HMAC: hash the data together with a key. The key was already mixed into the
// two states.
static void hash_with_key(const uint32_t inner[8], const uint32_t outer[8], const uint8_t* data, size_t size, uint8_t hash[SHA256_SIZE]) {
    uint32_t state[8];

    memcpy(state, inner, sizeof(state));
    finish(state, BLOCK_SIZE, data, size, hash);
    memcpy(state, outer, sizeof(state));
    finish(state, BLOCK_SIZE, hash, SHA256_SIZE, hash);
}

// Mix a key into the two states.
static void use_key(const uint8_t* key, size_t size, uint32_t inner[8], uint32_t outer[8]) {
    uint8_t block[BLOCK_SIZE] = { 0 };

    memcpy(block, key, size < BLOCK_SIZE ? size : BLOCK_SIZE);
    for (int i = 0; i < BLOCK_SIZE; i++) {
        block[i] ^= 0x36;
    }
    memcpy(inner, start_state, sizeof(start_state));
    add_block(inner, block);
    for (int i = 0; i < BLOCK_SIZE; i++) {
        block[i] ^= 0x36 ^ 0x5C;
    }
    memcpy(outer, start_state, sizeof(start_state));
    add_block(outer, block);
    memset(block, 0, sizeof(block));
}

void sha256_with_key(const uint8_t* key, size_t key_size, const void* data, size_t size, uint8_t hash[SHA256_SIZE]) {
    uint32_t inner[8];
    uint32_t outer[8];

    use_key(key, key_size, inner, outer);
    hash_with_key(inner, outer, data, size, hash);
}

void password_hash(const char* password, const uint8_t salt[SALT_SIZE], uint32_t rounds, uint8_t hash[SHA256_SIZE]) {
    uint32_t inner[8];
    uint32_t outer[8];
    uint8_t first[SALT_SIZE + 4] = { 0 };
    uint8_t round[SHA256_SIZE];

    use_key((const uint8_t*) password, strlen(password), inner, outer);
    memcpy(first, salt, SALT_SIZE);
    first[SALT_SIZE + 3] = 1;
    hash_with_key(inner, outer, first, sizeof(first), round);
    memcpy(hash, round, SHA256_SIZE);

    for (uint32_t i = 1; i < rounds; i++) {
        hash_with_key(inner, outer, round, sizeof(round), round);
        for (int j = 0; j < SHA256_SIZE; j++) {
            hash[j] ^= round[j];
        }
    }
}
