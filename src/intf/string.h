#pragma once

#include <stdbool.h>
#include <stddef.h>

// GCC can call the first four by itself, so they must always exist.
void* memcpy(void* to, const void* from, size_t size);
void* memmove(void* to, const void* from, size_t size);
void* memset(void* to, int value, size_t size);
int memcmp(const void* a, const void* b, size_t size);

size_t strlen(const char* str);
int strcmp(const char* a, const char* b);

char to_upper(char character);
char to_lower(char character);

// Compare without caring about upper or lower case.
bool same_name(const char* a, const char* b);
