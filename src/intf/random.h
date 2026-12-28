#pragma once

#include <stddef.h>
#include <stdint.h>

// Fill memory with numbers that are different every time.
void random_bytes(uint8_t* data, size_t size);
