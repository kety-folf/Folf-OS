#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Unpack zlib data, like in PNG files. True if it gave exactly to_size bytes.
bool inflate(const uint8_t* data, size_t size, uint8_t* to, size_t to_size);

// The same, but it can give fewer.
bool inflate_part(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* unpacked);

void* memset(void* to, int value, size_t size); // from folf.c, or the kernel
