#include "string.h"

#include <stdint.h>

// The CPU has fast instructions for filling and copying.
void* memcpy(void* to, const void* from, size_t size) {
    void* result = to;
    __asm__ volatile ("rep movsb" : "+D"(to), "+S"(from), "+c"(size) : : "memory");
    return result;
}

void* memmove(void* to, const void* from, size_t size) {
    uint8_t* t = to;
    const uint8_t* f = from;

    if (t < f) {
        return memcpy(to, from, size);
    }

    for (size_t i = size; i > 0; i--) {
        t[i - 1] = f[i - 1];
    }

    return to;
}

void* memset(void* to, int value, size_t size) {
    void* result = to;
    __asm__ volatile ("rep stosb" : "+D"(to), "+c"(size) : "a"(value) : "memory");
    return result;
}

int memcmp(const void* a, const void* b, size_t size) {
    const uint8_t* x = a;
    const uint8_t* y = b;

    for (size_t i = 0; i < size; i++) {
        if (x[i] != y[i]) {
            return x[i] - y[i];
        }
    }

    return 0;
}

size_t strlen(const char* str) {
    size_t length = 0;

    while (str[length] != '\0') {
        length++;
    }

    return length;
}

int strcmp(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }

    return (uint8_t) *a - (uint8_t) *b;
}
