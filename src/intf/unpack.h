#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Unpack what NTFS and Btrfs pack to save space. The data comes from a drive, so nothing in it
// is trusted. All return false if it is damaged or doesn't fit. Otherwise done says how many
// bytes there were.

bool unpack_lznt1(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done);
bool unpack_lzo(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done);
bool unpack_zlib(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done);
bool unpack_zstd(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done);
