#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Ed25519: whoever has the private key can sign something, and everyone with the
// public key can check that. Folf-OS only checks.
#define SIGNATURE_KEY_SIZE 32
#define SIGNATURE_SIZE 64

bool signature_check(const uint8_t public_key[SIGNATURE_KEY_SIZE], const void* data, size_t size, const uint8_t signature[SIGNATURE_SIZE]);
