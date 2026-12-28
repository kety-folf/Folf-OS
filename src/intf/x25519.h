#pragma once

#include <stdint.h>

// Agree on a secret with someone while others listen. Both choose a random
// private key and send each other the public key made from it. Then both can
// calculate the same secret, but nobody else can.
#define X25519_SIZE 32

void x25519_public_key(const uint8_t private_key[X25519_SIZE], uint8_t public_key[X25519_SIZE]);

// All zeros if their key is not a real one. Then don't use it.
void x25519_secret(const uint8_t private_key[X25519_SIZE], const uint8_t their_public_key[X25519_SIZE], uint8_t secret[X25519_SIZE]);
