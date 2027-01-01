#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Read the signed text files that tools/packages.py makes. They look like
//
//   folf-packages 1
//   signature <of everything after this line>
//   ...

#define TEXT_NOT_SIGNED "it isn't signed by the makers of Folf-OS"
#define TEXT_BAD "it is damaged, or for a newer Folf-OS"

// What is left to read
struct Text {
    const char* position;
    const char* end;
};

// Check the first line and the signature. Then text is the part that was
// signed. Returns what is wrong, or NULL.
const char* text_open_signed(const char* data, uint32_t size, const char* first_line, const uint8_t public_key[32], struct Text* text);

// Skip these exact characters. False if there is something else.
bool text_skip(struct Text* text, const char* expected);

// Read as many of these characters as there are. There must be at least one,
// and room for a zero at the end.
bool text_read_word(struct Text* text, bool (*is_allowed)(char), char* word, size_t size);
bool text_read_number(struct Text* text, uint64_t* number);
bool text_read_hex(struct Text* text, uint8_t* data, size_t size);

// For text_read_word
bool text_is_name(char character); // small letters and numbers
bool text_is_version(char character); // and dots
bool text_is_description(char character); // anything on one line
