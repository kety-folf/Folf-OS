#include "signed_text.h"
#include "signature.h"
#include "string.h"

bool text_skip(struct Text* text, const char* expected) {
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

bool text_is_name(char character) {
    return is_digit(character) || (character >= 'a' && character <= 'z');
}

bool text_is_version(char character) {
    return text_is_name(character) || character == '.';
}

bool text_is_description(char character) {
    return character >= ' ' && character <= '~';
}

bool text_read_word(struct Text* text, bool (*is_allowed)(char), char* word, size_t size) {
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

bool text_read_number(struct Text* text, uint64_t* number) {
    char digits[19]; // always fits in 64 bits

    if (!text_read_word(text, is_digit, digits, sizeof(digits))) {
        return false;
    }
    *number = 0;
    for (const char* digit = digits; *digit != '\0'; digit++) {
        *number = *number * 10 + (*digit - '0');
    }
    return true;
}

bool text_read_hex(struct Text* text, uint8_t* data, size_t size) {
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

const char* text_open_signed(const char* data, uint32_t size, const char* first_line, const uint8_t public_key[32], struct Text* text) {
    uint8_t signature[SIGNATURE_SIZE];

    *text = (struct Text) { data, data + size };
    if (!text_skip(text, first_line) || !text_skip(text, "\nsignature ")
        || !text_read_hex(text, signature, sizeof(signature)) || !text_skip(text, "\n")) {
        return TEXT_BAD;
    }
    if (!signature_check(public_key, text->position, text->end - text->position, signature)) {
        return TEXT_NOT_SIGNED;
    }
    return NULL;
}
