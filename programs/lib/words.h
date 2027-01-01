#pragma once

#include "folf.h"

// Puts text together for people. Each of these adds to a text that is in an array of this
// size, and leaves out what doesn't fit.

void add_text(char* text, size_t size, const char* more);
void add_number(char* text, size_t size, uint64_t number); // "1234567"
void add_long_number(char* text, size_t size, uint64_t number); // "1,234,567"
void add_size(char* text, size_t size, uint64_t bytes); // "812 bytes", "1.4 KB" or "23 MB"
void add_time(char* text, size_t size, uint64_t ms); // "0:07", "3:21:10" or "2 days 3:21:10"
