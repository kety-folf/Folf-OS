#include "string.h"

char to_upper(char character) {
    return character >= 'a' && character <= 'z' ? character - 32 : character;
}

char to_lower(char character) {
    return character >= 'A' && character <= 'Z' ? character + 32 : character;
}

bool same_name(const char* a, const char* b) {
    while (*a != '\0' && to_upper(*a) == to_upper(*b)) {
        a++;
        b++;
    }

    return *a == *b;
}
