#pragma once

#include <stddef.h>
#include <stdint.h>

#define SHA256_SIZE 32

// Turn any data into 32 bytes that can't be turned back.
void sha256(const void* data, size_t size, uint8_t hash[SHA256_SIZE]);

// The same for a password, but slow on purpose (PBKDF2), so that trying many
// passwords takes too long. The salt makes equal passwords look different.
#define PASSWORD_SIZE 64 // with the zero at the end
#define SALT_SIZE 16
void password_hash(const char* password, const uint8_t salt[SALT_SIZE], uint32_t rounds, uint8_t hash[SHA256_SIZE]);
