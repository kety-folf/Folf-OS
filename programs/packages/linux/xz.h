#pragma once

#include "folf.h"

// Unpacks .xz files, the way that Debian packs everything. The hash of the file must be
// checked before, so the checksums inside aren't looked at. Damaged files are still safe.

// How big it is when unpacked. 0 if this isn't an .xz file.
uint64_t xz_size(const uint8_t* data, size_t size);

// Unpack all of it. The size must be the one from xz_size.
bool xz_unpack(const uint8_t* data, size_t size, uint8_t* to, size_t to_size);
