#pragma once

#include "sha256.h"

#include <stdint.h>

// The signed file about the newest Folf-OS, made by tools/packages.py:
//
//   folf-system 1
//   signature <of everything after this line>
//   system 2
//   version 1.1
//   kernel 192080 <SHA-256 of the file>
//   about Adds a clock

#define SYSTEM_FILE_SIZE 1024 // the biggest it can be
#define MAX_KERNEL_SIZE (16 * 1024 * 1024)

struct SystemVersion {
    uint64_t number;
    char version[9];
    char about[71];
    uint32_t size;
    uint8_t hash[SHA256_SIZE];
};

// Returns what is wrong, or NULL.
const char* system_version_read(const char* data, uint32_t size, const uint8_t public_key[32], struct SystemVersion* system);
