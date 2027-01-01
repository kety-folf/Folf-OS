#pragma once

#include "folf.h"

// Web pages use Unicode, but the screen only has 256 characters.

// Read one character and go to the next. Position must be before the end.
uint32_t read_utf8(const char* text, size_t length, size_t* position);

// The same, but also understands entities like &amp; and &#65;
uint32_t read_character(const char* text, size_t length, size_t* position);

// What to show for a character: a few characters of the font, or nothing. Uses
// one if that is enough.
const char* to_font(uint32_t character, char one[2]);
