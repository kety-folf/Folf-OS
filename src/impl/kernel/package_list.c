#include "package_list.h"
#include "signature.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

#define NOT_SIGNED "the package list isn't signed by the makers of Folf-OS"
#define BAD_LIST "the package list is damaged, or for a newer Folf-OS"

// What is left to read
struct Text {
    const char* position;
    const char* end;
};

// Skip these exact characters. False if there is something else.
static bool skip(struct Text* text, const char* expected) {
    size_t length = strlen(expected);

    if ((size_t) (text->end - text->position) < length || memcmp(text->position, expected, length) != 0) {
        return false;
    }
    text->position += length;
    return true;
}

static bool is_digit(char character) {
    return character >= '0' && character <= '9';
}

static bool is_name_character(char character) {
    return is_digit(character) || (character >= 'a' && character <= 'z');
}

static bool is_version_character(char character) {
    return is_name_character(character) || character == '.';
}

static bool is_description_character(char character) {
    return character >= ' ' && character <= '~';
}

// Read as many of these characters as there are. There must be at least one,
// and room for a zero at the end.
static bool read_word(struct Text* text, bool (*is_allowed)(char), char* word, size_t size) {
    size_t length = 0;

    while (text->position < text->end && is_allowed(*text->position)) {
        if (length == size - 1) {
            return false;
        }
        word[length++] = *text->position++;
    }
    word[length] = '\0';
    return length > 0;
}

static bool read_number(struct Text* text, uint64_t* number) {
    char digits[19]; // always fits in 64 bits

    if (!read_word(text, is_digit, digits, sizeof(digits))) {
        return false;
    }
    *number = 0;
    for (const char* digit = digits; *digit != '\0'; digit++) {
        *number = *number * 10 + (*digit - '0');
    }
    return true;
}

static bool read_hex(struct Text* text, uint8_t* data, size_t size) {
    if ((size_t) (text->end - text->position) < 2 * size) {
        return false;
    }

    for (size_t i = 0; i < 2 * size; i++) {
        char character = *text->position++;
        uint8_t value;

        if (is_digit(character)) {
            value = character - '0';
        } else if (character >= 'a' && character <= 'f') {
            value = character - 'a' + 10;
        } else {
            return false;
        }
        data[i / 2] = data[i / 2] << 4 | value;
    }
    return true;
}

static bool read_package(struct Text* text, struct Package* package) {
    uint64_t size;

    if (!skip(text, "package ") || !read_word(text, is_name_character, package->name, sizeof(package->name))
        || !skip(text, " ") || !read_word(text, is_version_character, package->version, sizeof(package->version))
        || !skip(text, " ") || !read_number(text, &size)
        || !skip(text, " ") || !read_hex(text, package->hash, SHA256_SIZE)
        || !skip(text, " ") || !read_word(text, is_description_character, package->description, sizeof(package->description))
        || !skip(text, "\n")) {
        return false;
    }

    package->size = size;
    return size > 0 && size <= MAX_PACKAGE_SIZE;
}

// Read the signed part.
static const char* read_packages(struct Text text, struct PackageList* list) {
    list->count = 0;
    if (!skip(&text, "number ") || !read_number(&text, &list->number) || !skip(&text, "\n")) {
        return BAD_LIST;
    }

    while (text.position < text.end) {
        struct Package* package = &list->packages[list->count];

        if (list->count == MAX_PACKAGES || !read_package(&text, package) || package_list_find(list, package->name) != NULL) {
            return BAD_LIST;
        }
        list->count++;
    }

    return NULL;
}

const char* package_list_read(const char* data, uint32_t size, const uint8_t public_key[32], struct PackageList* list) {
    struct Text text = { data, data + size };
    uint8_t signature[SIGNATURE_SIZE];

    if (!skip(&text, "folf-packages 1\nsignature ") || !read_hex(&text, signature, sizeof(signature)) || !skip(&text, "\n")) {
        return BAD_LIST;
    }
    // believe nothing before this
    if (!signature_check(public_key, text.position, text.end - text.position, signature)) {
        return NOT_SIGNED;
    }
    return read_packages(text, list);
}

const struct Package* package_list_find(const struct PackageList* list, const char* name) {
    for (int i = 0; i < list->count; i++) {
        if (strcmp(list->packages[i].name, name) == 0) {
            return &list->packages[i];
        }
    }

    return NULL;
}
