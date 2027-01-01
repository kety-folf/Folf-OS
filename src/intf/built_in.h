#pragma once

#include <stdbool.h>
#include <stdint.h>

// Programs that are a part of the kernel file, so that updates bring them too
// (see programs/built_in). They run like any other program, without any more
// permissions.

// Find one by name. False if there is none.
bool built_in_find(const char* name, const uint8_t** data, uint32_t* size);

// The certificates that Linux programs can trust, as text (see src/data).
const uint8_t* built_in_certificates(uint32_t* size);
