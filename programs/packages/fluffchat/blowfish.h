#pragma once

#include "folf.h"

// The Blowfish cipher, as the Python version of Fluffchat uses it.

#define BLOWFISH_BLOCK 8

void blowfish_start(const void* key, size_t size); // 4 to 56 bytes

// One block of 8 bytes. To and from can be the same.
void blowfish_encrypt(uint8_t to[BLOWFISH_BLOCK], const uint8_t from[BLOWFISH_BLOCK]);
void blowfish_decrypt(uint8_t to[BLOWFISH_BLOCK], const uint8_t from[BLOWFISH_BLOCK]);
