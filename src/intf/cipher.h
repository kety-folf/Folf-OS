#pragma once

#include <stdbool.h>
#include <stdint.h>

// ChaCha20-Poly1305: hide data, and notice if anyone changed it. Never use the
// same key and nonce for two different messages.
#define CIPHER_KEY_SIZE 32
#define CIPHER_NONCE_SIZE 12
#define CIPHER_TAG_SIZE 16

// Encrypt the data in place. The header isn't hidden, but can't be changed
// either.
void cipher_lock(const uint8_t key[CIPHER_KEY_SIZE], const uint8_t nonce[CIPHER_NONCE_SIZE],
    const uint8_t* header, uint32_t header_size, uint8_t* data, uint32_t size, uint8_t tag[CIPHER_TAG_SIZE]);

// The other way around. False, with the data untouched, if anything is not
// exactly as it was.
bool cipher_unlock(const uint8_t key[CIPHER_KEY_SIZE], const uint8_t nonce[CIPHER_NONCE_SIZE],
    const uint8_t* header, uint32_t header_size, uint8_t* data, uint32_t size, const uint8_t tag[CIPHER_TAG_SIZE]);

// Compare secrets, always taking the same time.
bool cipher_is_same(const uint8_t* a, const uint8_t* b, uint32_t size);
