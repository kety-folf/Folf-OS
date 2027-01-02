#pragma once

#include "folf.h"

// The messages of Fluffchat, in the same form as in the Python version:
//
//   02/01/2027 19:40 kety <SEP> hi!
//
// as UTF-8, then base64, and then Blowfish. Each block of 8 bytes is encrypted by itself (ECB),
// and the last one takes bytes from the one before it if it isn't full (ciphertext stealing). If it
// is full, it is encrypted twice.
//
// Everyone on a server needs the same key. The server doesn't know it, and only passes messages on.
// The usual one is in the source code of every version, so it does NOT keep anything secret.

#define MESSAGE_USUAL_KEY "thisIsATest"
#define MESSAGE_KEY_MIN 4 // letters, because of Blowfish
#define MESSAGE_KEY_SIZE 57 // with the zero at the end

#define MESSAGE_SIZE 1024 // the server and the Python version read this much at once
#define MESSAGE_PLAIN_SIZE (MESSAGE_SIZE / 4 * 3) // before base64
#define MESSAGE_NAME_SIZE 33 // with the zero at the end
#define MESSAGE_DATE_SIZE 17 // "02/01/2027 19:40"
#define MESSAGE_TEXT_SIZE (MESSAGE_PLAIN_SIZE - MESSAGE_DATE_SIZE - MESSAGE_NAME_SIZE - 7) // and "<SEP>"

void message_start(const char* key); // call this first, and again for another key

// Returns the size. The date can be empty.
size_t message_make(uint8_t to[MESSAGE_SIZE], const char* date, const char* name, const char* text);

// Several messages can arrive at once, with nothing between them. This finds the first one and
// decodes it into text, which needs room for size bytes. Returns how much of the data it used, or 0
// if it can't be read, maybe because more of it still has to arrive.
size_t message_open(const uint8_t* data, size_t size, char* text);

// Writes what message_open gave for people: "02/01/2027 19:40 kety: hi!". The font only has
// ASCII, so other letters become "?".
void message_show(const char* text, char* line, size_t size);
