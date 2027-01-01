#pragma once

#include "folf.h"

#define ADDRESS_SIZE 1400

// Find out where a link goes. Base is the address of the page, and the link is
// as it stands in the page. False if it isn't a web page, or too long.
bool join_address(const char* base, const char* link, size_t link_length, char address[ADDRESS_SIZE]);

// Turn what someone typed into an address. Uses HTTPS unless told otherwise.
bool complete_address(const char* typed, char address[ADDRESS_SIZE]);

// The part after #, or NULL. That is a place in the page.
const char* find_place(const char* address);

bool starts_with(const char* text, const char* start); // ignores upper case in text
