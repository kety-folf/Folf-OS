#include "message.h"
#include "blowfish.h"
#include "words.h"

#define SEPARATOR "<SEP>"
#define SEPARATOR_SIZE 5

static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void message_start(const char* key) {
    blowfish_start(key, strlen(key));
}

// ---- Base64 ----

static size_t to_base64(uint8_t* to, const char* text, size_t size) {
    size_t length = 0;

    for (size_t i = 0; i < size; i += 3) {
        uint32_t bits = (uint8_t) text[i] << 16;

        bits |= i + 1 < size ? (uint8_t) text[i + 1] << 8 : 0;
        bits |= i + 2 < size ? (uint8_t) text[i + 2] : 0;
        to[length++] = digits[bits >> 18];
        to[length++] = digits[bits >> 12 & 63];
        to[length++] = i + 1 < size ? digits[bits >> 6 & 63] : '=';
        to[length++] = i + 2 < size ? digits[bits & 63] : '=';
    }
    return length;
}

static int digit_value(uint8_t letter) {
    for (int i = 0; i < 64; i++) {
        if (digits[i] == letter) {
            return i;
        }
    }
    return -1;
}

// Only the end of a message can have "=".
static bool is_base64(const uint8_t* text, size_t size, bool is_end) {
    size_t length = size;

    while (is_end && size - length < 2 && text[length - 1] == '=') {
        length--;
    }
    for (size_t i = 0; i < length; i++) {
        if (digit_value(text[i]) < 0) {
            return false;
        }
    }
    return true;
}

// It is already checked, and its size is a multiple of 4. To and from can be the same.
static size_t from_base64(char* to, const uint8_t* from, size_t size) {
    size_t length = 0;

    for (size_t i = 0; i < size; i += 4) {
        int count = from[i + 2] == '=' ? 1 : from[i + 3] == '=' ? 2 : 3;
        uint32_t bits = 0;

        for (int j = 0; j < 4; j++) {
            bits = bits << 6 | (j <= count ? digit_value(from[i + j]) : 0);
        }
        for (int j = 0; j < count; j++) {
            to[length++] = bits >> (16 - 8 * j);
        }
    }
    return length;
}

// ---- Making one ----

size_t message_make(uint8_t to[MESSAGE_SIZE], const char* date, const char* name, const char* text) {
    char plain[MESSAGE_PLAIN_SIZE + 1] = "";

    add_text(plain, sizeof(plain), date);
    add_text(plain, sizeof(plain), date[0] != '\0' ? " " : "");
    add_text(plain, sizeof(plain), name);
    add_text(plain, sizeof(plain), " " SEPARATOR " ");
    add_text(plain, sizeof(plain), text);

    size_t size = to_base64(to, plain, strlen(plain)); // always more than one block
    size_t rest = size % BLOWFISH_BLOCK; // 0 or 4
    size_t blocks = size - rest;
    uint8_t* last = to + blocks - BLOWFISH_BLOCK;
    uint8_t mixed[BLOWFISH_BLOCK];

    for (size_t i = 0; i < blocks; i += BLOWFISH_BLOCK) {
        blowfish_encrypt(to + i, to + i);
    }
    // Without a rest, this encrypts the last block twice. So does the Python library.
    memcpy(mixed, to + blocks, rest);
    memcpy(mixed + rest, last + rest, BLOWFISH_BLOCK - rest);
    memcpy(to + blocks, last, rest);
    blowfish_encrypt(last, mixed);
    return size;
}

// ---- Reading them ----

#define MOST_REST 4

// The other way around: the last full block and the rest after it
static void open_end(uint8_t* to, const uint8_t* from, size_t rest) {
    uint8_t mixed[BLOWFISH_BLOCK];
    uint8_t first[BLOWFISH_BLOCK];

    blowfish_decrypt(mixed, from);
    memcpy(first, from + BLOWFISH_BLOCK, rest);
    memcpy(first + rest, mixed + rest, BLOWFISH_BLOCK - rest);
    blowfish_decrypt(to, first);
    memcpy(to + BLOWFISH_BLOCK, mixed, rest);
}

static const char* find_separator(const char* text) {
    for (size_t left = strlen(text); left >= SEPARATOR_SIZE; left--, text++) {
        if (memcmp(text, SEPARATOR, SEPARATOR_SIZE) == 0) {
            return text;
        }
    }
    return NULL;
}

// The end is encrypted in another way than what is before it, and with the wrong way what comes
// out isn't base64. So try each block as the end, until one can't be before the end.
size_t message_open(const uint8_t* data, size_t size, char* text) {
    uint8_t* opened = (uint8_t*) text;
    uint8_t end[BLOWFISH_BLOCK + MOST_REST];
    size_t end_start = 0;
    size_t used = 0;

    for (size_t start = 0; start + BLOWFISH_BLOCK <= size; start += BLOWFISH_BLOCK) {
        for (size_t rest = 0; rest <= MOST_REST && start + BLOWFISH_BLOCK + rest <= size; rest += MOST_REST) {
            uint8_t maybe[BLOWFISH_BLOCK + MOST_REST];

            open_end(maybe, data + start, rest);
            if (is_base64(maybe, BLOWFISH_BLOCK + rest, true)) {
                memcpy(end, maybe, BLOWFISH_BLOCK + rest);
                end_start = start;
                used = start + BLOWFISH_BLOCK + rest;
            }
        }
        uint8_t block[BLOWFISH_BLOCK];
        blowfish_decrypt(block, data + start);
        if (!is_base64(block, BLOWFISH_BLOCK, false)) {
            break;
        }
        memcpy(opened + start, block, BLOWFISH_BLOCK);
    }
    if (used == 0) {
        return 0;
    }
    memcpy(opened + end_start, end, used - end_start);
    text[from_base64(text, opened, used)] = '\0';
    return find_separator(text) != NULL ? used : 0;
}

static void add_shown(char* line, size_t size, const char* from, const char* end) {
    size_t length = strlen(line);

    for (; from < end && length + 1 < size; from++) {
        uint8_t letter = *from;

        if (letter >= ' ' && letter != 127 && (letter & 0xC0) != 0x80) { // not the middle of a letter
            line[length++] = letter < 127 ? letter : '?';
        }
    }
    line[length] = '\0';
}

void message_show(const char* text, char* line, size_t size) {
    const char* name_end = find_separator(text);
    const char* said = name_end + SEPARATOR_SIZE;

    while (name_end > text && name_end[-1] == ' ') {
        name_end--;
    }
    while (*said == ' ') { // the Python version leaves some there
        said++;
    }
    line[0] = '\0';
    add_shown(line, size, text, name_end);
    add_text(line, size, ": ");
    add_shown(line, size, said, said + strlen(said));
}
