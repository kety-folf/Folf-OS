#include "trust.h"
#include "debian_keys.h"
#include "../../../src/intf/sha256.h"

// The signatures are RSA with keys of 4096 bits, in the format of OpenPGP (RFC 9580). To
// check one: signature to the power of 65537, modulo the key, must be the hash with some
// fixed bytes before it.

#pragma GCC optimize("O2")

#define WORDS (DEBIAN_KEY_SIZE / 8)
#define MAX_SIGNATURES 4096 // bytes

// ---- RSA ----

static void read_big(uint64_t number[WORDS], const uint8_t* data) {
    for (int i = 0; i < WORDS; i++) {
        number[i] = 0;
        for (int j = 0; j < 8; j++) {
            number[i] |= (uint64_t) data[DEBIAN_KEY_SIZE - 1 - i * 8 - j] << j * 8;
        }
    }
}

static bool is_smaller(const uint64_t a[WORDS], const uint64_t b[WORDS]) {
    for (int i = WORDS - 1; i >= 0; i--) {
        if (a[i] != b[i]) {
            return a[i] < b[i];
        }
    }
    return false;
}

// a = a + b modulo the key, when both are smaller than the key
static void add_big(uint64_t a[WORDS], const uint64_t b[WORDS], const uint64_t key[WORDS]) {
    unsigned __int128 sum = 0;

    for (int i = 0; i < WORDS; i++) {
        sum += (unsigned __int128) a[i] + b[i];
        a[i] = sum;
        sum >>= 64;
    }
    if (sum != 0 || !is_smaller(a, key)) {
        uint64_t borrowed = 0;

        for (int i = 0; i < WORDS; i++) {
            unsigned __int128 difference = (unsigned __int128) a[i] - key[i] - borrowed;
            a[i] = difference;
            borrowed = difference >> 64 != 0;
        }
    }
}

static void multiply_big(uint64_t a[WORDS], const uint64_t b[WORDS], const uint64_t key[WORDS]) {
    uint64_t result[WORDS] = { 0 };

    for (int bit = WORDS * 64 - 1; bit >= 0; bit--) {
        add_big(result, result, key);
        if (b[bit / 64] >> bit % 64 & 1) {
            add_big(result, a, key);
        }
    }
    memcpy(a, result, sizeof(result));
}

static bool check_signature(const uint8_t* signature, const uint8_t* key_data, const uint8_t hash[32]) {
    static const uint8_t sha256_name[] = { 0x30, 0x31, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 };
    uint8_t expected[DEBIAN_KEY_SIZE];
    uint64_t key[WORDS], start[WORDS], number[WORDS], wanted[WORDS];
    size_t end = sizeof(expected) - 32 - sizeof(sha256_name);

    memset(expected, 0xFF, sizeof(expected));
    expected[0] = 0;
    expected[1] = 1;
    expected[end - 1] = 0;
    memcpy(expected + end, sha256_name, sizeof(sha256_name));
    memcpy(expected + sizeof(expected) - 32, hash, 32);
    read_big(wanted, expected);

    read_big(key, key_data);
    read_big(start, signature);
    if (!is_smaller(start, key)) {
        return false;
    }
    memcpy(number, start, sizeof(number));
    for (int i = 0; i < 16; i++) {
        multiply_big(number, number, key);
    }
    multiply_big(number, start, key);
    return memcmp(number, wanted, sizeof(wanted)) == 0;
}

// ---- OpenPGP ----

// One signature, without what says its size. The text was added to the hash already.
static bool is_good_signature(const uint8_t* data, size_t size, const struct Sha256* text) {
    struct Sha256 sha = *text;
    uint8_t hash[32];

    // version 4, of a text, with RSA and SHA-256
    if (size < 6 || data[0] != 4 || data[1] != 1 || data[2] != 1 || data[3] != 8) {
        return false;
    }
    size_t hashed = 6 + (data[4] << 8 | data[5]);
    if (hashed + 2 > size) {
        return false;
    }
    size_t at = hashed + 2 + (data[hashed] << 8 | data[hashed + 1]) + 2;
    if (at + 2 > size) {
        return false;
    }
    size_t bits = data[at] << 8 | data[at + 1];
    size_t length = (bits + 7) / 8;
    at += 2;
    if (length > DEBIAN_KEY_SIZE || length != size - at) {
        return false;
    }

    uint8_t end[6] = { 4, 0xFF, hashed >> 24, hashed >> 16, hashed >> 8, hashed };
    sha256_add(&sha, data, hashed);
    sha256_add(&sha, end, sizeof(end));
    sha256_finish(&sha, hash);

    uint8_t signature[DEBIAN_KEY_SIZE] = { 0 };
    memcpy(signature + DEBIAN_KEY_SIZE - length, data + at, length);
    for (size_t i = 0; i < sizeof(debian_keys) / sizeof(debian_keys[0]); i++) {
        if (check_signature(signature, debian_keys[i], hash)) {
            return true;
        }
    }
    return false;
}

static bool has_good_signature(const uint8_t* data, size_t size, const struct Sha256* text) {
    size_t at = 0;

    while (at < size) {
        uint8_t kind = data[at++];
        size_t length = 0;
        int length_size = kind & 0x40 ? 1 : 1 << (kind & 3);

        if (!(kind & 0x80) || (!(kind & 0x40) && (kind & 3) == 3) || (size_t) length_size > size - at) {
            return false;
        }
        if ((kind & 0x40) && data[at] >= 192) { // the newer way to write a size
            if (data[at] >= 224 || size - at < 2) {
                return false;
            }
            length = ((data[at] - 192) << 8) + data[at + 1] + 192;
            at += 2;
        } else {
            for (int i = 0; i < length_size; i++) {
                length = length << 8 | data[at++];
            }
        }
        if (length > size - at) {
            return false;
        }
        bool is_signature = (kind & 0x40 ? kind & 0x3F : kind >> 2 & 15) == 2;
        if (is_signature && is_good_signature(data + at, length, text)) {
            return true; // one is enough
        }
        at += length;
    }
    return false;
}

// ---- The file ----

static int read_letter(char letter) {
    return letter >= 'A' && letter <= 'Z' ? letter - 'A' : letter >= 'a' && letter <= 'z' ? letter - 'a' + 26
        : letter >= '0' && letter <= '9' ? letter - '0' + 52 : letter == '+' ? 62 : letter == '/' ? 63 : -1;
}

// Get the next line, without its end. False at the end.
static bool next_line(const char** data, const char* end, const char** line, size_t* length) {
    const char* at = *data;

    if (at >= end) {
        return false;
    }
    *line = at;
    while (at < end && *at != '\n') {
        at++;
    }
    *length = at - *line;
    *data = at < end ? at + 1 : end;
    while (*length > 0 && ((*line)[*length - 1] == '\r' || (*line)[*length - 1] == ' ' || (*line)[*length - 1] == '\t')) {
        (*length)--;
    }
    return true;
}

static bool is_line(const char* line, size_t length, const char* text) {
    return strlen(text) == length && memcmp(line, text, length) == 0;
}

const char* trust_read(const char* data, size_t size, char* room, struct Release* release) {
    static const char bad[] = "it isn't signed in the right way";
    static uint8_t signatures[MAX_SIGNATURES];
    const char* end = data + size;
    const char* line;
    size_t length;
    size_t used = 0;
    struct Sha256 sha;

    if (!next_line(&data, end, &line, &length) || !is_line(line, length, "-----BEGIN PGP SIGNED MESSAGE-----")) {
        return bad;
    }
    do { // settings, until an empty line
        if (!next_line(&data, end, &line, &length)) {
            return bad;
        }
    } while (length > 0);

    sha256_start(&sha);
    while (true) {
        if (!next_line(&data, end, &line, &length)) {
            return bad;
        }
        if (is_line(line, length, "-----BEGIN PGP SIGNATURE-----")) {
            break;
        }
        if (length >= 2 && line[0] == '-' && line[1] == ' ') {
            line += 2; // so that no line in the text looks like the end
            length -= 2;
        } else if (length > 0 && line[0] == '-') {
            return bad;
        }
        if (used > 0) {
            sha256_add(&sha, "\r\n", 2);
        }
        sha256_add(&sha, line, length);
        memcpy(room + used, line, length);
        used += length;
        room[used++] = '\n';
    }

    do {
        if (!next_line(&data, end, &line, &length)) {
            return bad;
        }
    } while (length > 0);
    size_t signatures_size = 0;
    uint32_t bits = 0;
    int num_bits = 0;
    while (next_line(&data, end, &line, &length) && length > 0 && line[0] != '=' && line[0] != '-') {
        for (size_t i = 0; i < length && line[i] != '='; i++) {
            int value = read_letter(line[i]);

            if (value < 0 || signatures_size == sizeof(signatures)) {
                return bad;
            }
            bits = bits << 6 | value;
            num_bits += 6;
            if (num_bits >= 8) {
                num_bits -= 8;
                signatures[signatures_size++] = bits >> num_bits;
            }
        }
    }

    if (!has_good_signature(signatures, signatures_size, &sha)) {
        return "the signature isn't from Debian";
    }
    *release = (struct Release) { room, used };
    return NULL;
}

bool release_get(const struct Release* release, const char* name, char* value, size_t size) {
    const char* data = release->text;
    size_t name_length = strlen(name);
    const char* line;
    size_t length;

    while (next_line(&data, release->text + release->size, &line, &length)) {
        if (length > name_length + 2 && memcmp(line, name, name_length) == 0 && line[name_length] == ':' && line[name_length + 1] == ' ') {
            length -= name_length + 2;
            if (length >= size) {
                return false;
            }
            memcpy(value, line + name_length + 2, length);
            value[length] = '\0';
            return true;
        }
    }
    return false;
}

bool trust_read_hash(const char* text, uint8_t hash[32]) {
    for (int i = 0; i < 64; i++) {
        int digit = text[i] >= '0' && text[i] <= '9' ? text[i] - '0' : text[i] >= 'a' && text[i] <= 'f' ? text[i] - 'a' + 10 : -1;

        if (digit < 0) {
            return false;
        }
        hash[i / 2] = i % 2 == 0 ? digit << 4 : hash[i / 2] | digit;
    }
    return true;
}

bool release_find(const struct Release* release, const char* name, uint8_t hash[32], uint64_t* size) {
    const char* data = release->text;
    const char* line;
    size_t length;
    bool is_here = false;

    while (next_line(&data, release->text + release->size, &line, &length)) {
        if (length == 0 || line[0] != ' ') {
            is_here = is_line(line, length, "SHA256:"); // there are lists with other hashes too
            continue;
        }
        if (!is_here || length < 67 || line[65] != ' ') {
            continue;
        }
        size_t at = 66;
        while (at < length && line[at] == ' ') {
            at++;
        }
        *size = 0;
        while (at < length && line[at] >= '0' && line[at] <= '9' && *size < UINT32_MAX) {
            *size = *size * 10 + line[at++] - '0';
        }
        if (at < length && line[at] == ' ' && is_line(line + at + 1, length - at - 1, name)) {
            return trust_read_hash(line + 1, hash);
        }
    }
    return false;
}

bool trust_check_hash(const void* data, size_t size, const uint8_t hash[32]) {
    uint8_t real[32];

    sha256(data, size, real);
    return memcmp(real, hash, sizeof(real)) == 0;
}
