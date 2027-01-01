#pragma once

#include "folf.h"

// Makes sure that something really comes from Debian. Debian signs a list with the hashes
// of its lists of packages, and those have the hash of each package.

// Check the signature of an InRelease file, and take it apart. Afterwards, text is only
// what was signed. Returns what is wrong, or NULL.
struct Release {
    const char* text;
    size_t size;
};
const char* trust_read(const char* data, size_t size, char* room, struct Release* release);

// Get the value of a line like "Codename: trixie". False if there is none.
bool release_get(const struct Release* release, const char* name, char* value, size_t size);

// Get the hash and size of a file in it.
bool release_find(const struct Release* release, const char* name, uint8_t hash[32], uint64_t* size);

bool trust_check_hash(const void* data, size_t size, const uint8_t hash[32]);
bool trust_read_hash(const char* text, uint8_t hash[32]); // 64 letters
