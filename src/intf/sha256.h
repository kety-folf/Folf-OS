#pragma once

#include <stddef.h>
#include <stdint.h>

#define SHA256_SIZE 32

// Turn any data into 32 bytes that can't be turned back.
void sha256(const void* data, size_t size, uint8_t hash[SHA256_SIZE]);

// The same for data that comes in parts. Finishing doesn't change anything, so
// more can be added after it.
struct Sha256 {
    uint32_t state[8];
    uint8_t block[64]; // not in the state yet
    uint64_t size;
};
void sha256_start(struct Sha256* sha);
void sha256_add(struct Sha256* sha, const void* data, size_t size);
void sha256_finish(const struct Sha256* sha, uint8_t hash[SHA256_SIZE]);

// A hash that only someone with the key can make (HMAC). The key can be at most
// 64 bytes.
void sha256_with_key(const uint8_t* key, size_t key_size, const void* data, size_t size, uint8_t hash[SHA256_SIZE]);

// The same for a password, but slow on purpose (PBKDF2), so that trying many
// passwords takes too long. The salt makes equal passwords look different.
#define PASSWORD_SIZE 64 // with the zero at the end
#define SALT_SIZE 16
void password_hash(const char* password, const uint8_t salt[SALT_SIZE], uint32_t rounds, uint8_t hash[SHA256_SIZE]);
