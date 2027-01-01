#pragma once

#include <stddef.h>
#include <stdint.h>

// Like SHA-256, but bigger. Only signatures need it.
#define SHA512_SIZE 64

struct Sha512 {
    uint64_t state[8];
    uint8_t block[128]; // not in the state yet
    uint64_t size;
};

void sha512_start(struct Sha512* sha);
void sha512_add(struct Sha512* sha, const void* data, size_t size);
void sha512_finish(struct Sha512* sha, uint8_t hash[SHA512_SIZE]);
