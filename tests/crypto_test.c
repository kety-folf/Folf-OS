// Tests for the encryption. The expected values were made with another program,
// the "cryptography" library for Python. Runs on the build machine: make test
#include "cipher.h"
#include "sha256.h"
#include "sha512.h"
#include "signature.h"
#include "signature_data.h"
#include "string.h"
#include "x25519.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define CIPHER_EXPECTED "987a3603e53dbf4e9d995af9d48f752196ada06c8786040007a3ef590a02826a"
#define X25519_EXPECTED "6d5e62595af7ccceaf36a36b96b4da2145169d28ac73791cd5c3e4f9d008ae18"
#define KEY_EXPECTED "358e2222979d5a0a8722c907846f0f55850d6df4ca7ff186def633a593373538"

static void from_hex(const char* hex, uint8_t* data) {
    unsigned int value;
    for (; *hex; hex += 2) { CHECK(sscanf(hex, "%2x", &value) == 1); *data++ = value; }
}

static bool is_hex(const uint8_t* data, const char* hex) {
    uint8_t expected[256];
    from_hex(hex, expected);
    return memcmp(data, expected, strlen(hex) / 2) == 0;
}

// Always the same "random" data for a number.
static void fill(uint32_t number, uint8_t* data, uint32_t size) {
    uint8_t hash[32];
    for (uint32_t i = 0; i < size; i++) {
        uint32_t input[2] = { number, i / 32 };
        if (i % 32 == 0) sha256(input, 8, hash);
        data[i] = hash[i % 32];
    }
}

static struct Sha256 all;
static bool all_is(const char* hex) { uint8_t hash[32]; sha256_finish(&all, hash); return is_hex(hash, hex); }

static void test_hash() {
    uint8_t data[1000], one[32], parts[32], key[64];
    fill(1, data, sizeof(data));
    for (uint32_t size = 0; size < 1000; size++) {
        struct Sha256 sha;
        sha256(data, size, one);
        sha256_start(&sha);
        for (uint32_t i = 0; i < size;) {
            uint32_t part = rand() % 150;
            if (part > size - i) part = size - i;
            sha256_add(&sha, data + i, part);
            i += part;
            if (rand() % 4 == 0) sha256_finish(&sha, parts); // changes nothing
        }
        sha256_finish(&sha, parts);
        CHECK(memcmp(one, parts, 32) == 0);
    }
    sha256_start(&all);
    for (int n = 0; n < 300; n++) {
        fill(n, key, n % 65); fill(n + 1, data, n);
        sha256_with_key(key, n % 65, data, n, one);
        sha256_add(&all, one, 32);
    }
    CHECK(all_is(KEY_EXPECTED));
}

static void test_cipher() {
    static uint8_t data[4000], copy[4000];
    uint8_t key[32], nonce[12], header[40], tag[16];
    sha256_start(&all);
    for (uint32_t n = 0; n < 600; n++) {
        uint32_t size = n * n % 3001, header_size = n % 40;
        fill(4 * n, key, 32); fill(4 * n + 1, nonce, 12); fill(4 * n + 2, header, header_size); fill(4 * n + 3, data, size);
        memcpy(copy, data, size);
        cipher_lock(key, nonce, header, header_size, data, size, tag);
        sha256_add(&all, data, size); sha256_add(&all, tag, 16);

        // every change must be noticed
        uint8_t* place = n % 3 == 0 && size ? &data[rand() % size] : n % 3 == 1 && header_size ? &header[rand() % header_size] : &tag[rand() % 16];
        uint8_t bit = 1 << rand() % 8;
        *place ^= bit;
        CHECK(!cipher_unlock(key, nonce, header, header_size, data, size, tag));
        *place ^= bit;
        CHECK(!size || !cipher_unlock(key, nonce, header, header_size, data, size - 1, tag));
        CHECK(cipher_unlock(key, nonce, header, header_size, data, size, tag) && memcmp(data, copy, size) == 0);
    }
    memset(key, 255, 32);
    for (uint32_t n = 0; n < 20; n++) {
        memset(nonce, n, 12); memset(data, 255, 16 * n);
        cipher_lock(key, nonce, header, 0, data, 16 * n, tag);
        sha256_add(&all, data, 16 * n); sha256_add(&all, tag, 16);
    }
    CHECK(all_is(CIPHER_EXPECTED));
}

static void test_x25519() {
    uint8_t private_key[32], other[32], result[32];
    // from RFC 7748
    from_hex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", private_key);
    from_hex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", other);
    x25519_secret(private_key, other, result);
    CHECK(is_hex(result, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"));

    sha256_start(&all);
    for (int n = 0; n < 300; n++) {
        fill(10000 + n, private_key, 32); fill(20000 + n, other, 32);
        x25519_public_key(private_key, result); sha256_add(&all, result, 32);
        x25519_secret(private_key, other, result); sha256_add(&all, result, 32);
    }
    // numbers around the modulus: 2^255 - 17, - 16, - 21, then 2, 2^255 - 1 and 2^256 - 1
    static const uint8_t ends[6][2] = { { 0xEF, 0x7F }, { 0xF0, 0x7F }, { 0xEB, 0x7F }, { 2, 0 }, { 0xFF, 0x7F }, { 0xFF, 0xFF } };
    for (int n = 0; n < 6; n++) {
        memset(other, n == 3 ? 0 : 255, 32); other[0] = ends[n][0]; other[31] = ends[n][1];
        x25519_secret(private_key, other, result); sha256_add(&all, result, 32);
    }
    CHECK(all_is(X25519_EXPECTED));

    // useless keys give zeros
    static const uint8_t zeros[32] = { 0 };
    memset(other, 0, 32); x25519_secret(private_key, other, result); CHECK(memcmp(result, zeros, 32) == 0);
    other[0] = 1; x25519_secret(private_key, other, result); CHECK(memcmp(result, zeros, 32) == 0);
}

static void test_signatures() {
    uint8_t data[600], hash[64], key[32], signature[64];
    sha256_start(&all);
    for (int n = 0; n < 600; n++) {
        struct Sha512 sha;
        fill(n, data, n);
        sha512_start(&sha);
        sha512_add(&sha, data, n / 3); sha512_add(&sha, data + n / 3, n - n / 3);
        sha512_finish(&sha, hash);
        sha256_add(&all, hash, 64);
    }
    CHECK(all_is(SHA512_EXPECTED));

    // the first example in RFC 8032
    from_hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", key);
    from_hex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", signature);
    CHECK(signature_check(key, "", 0, signature));

    int count = sizeof(signatures) / sizeof(signatures[0]);
    for (int n = 0; n < count; n++) {
        from_hex(signatures[n].key, key); from_hex(signatures[n].signature, signature);
        fill(n, data, 7 * n);
        CHECK(signature_check(key, data, 7 * n, signature));
        for (int i = 0; i < 6; i++) {
            uint8_t* place = i % 3 == 0 && n > 0 ? &data[rand() % (7 * n)] : i % 3 == 1 ? &key[rand() % 32] : &signature[rand() % 64];
            uint8_t bit = 1 << rand() % 8;
            *place ^= bit;
            CHECK(!signature_check(key, data, 7 * n, signature));
            *place ^= bit;
        }
        CHECK(n == 0 || !signature_check(key, data, 7 * n - 1, signature));

        // the same signature written in another way: add the order to s
        static const uint8_t order[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14, [31] = 0x10 };
        int carry = 0;
        for (int i = 0; i < 32; i++) { carry += signature[32 + i] + order[i]; signature[32 + i] = carry; carry >>= 8; }
        CHECK(!signature_check(key, data, 7 * n, signature));
    }
    // all zeros, all ones, and noise
    for (int n = 0; n < 200; n++) {
        for (int i = 0; i < 32; i++) key[i] = n == 1 ? 255 : n > 1 ? rand() : 0;
        for (int i = 0; i < 64; i++) signature[i] = n == 1 ? 255 : n > 1 ? rand() : 0;
        signature[63] &= 15;
        CHECK(n == 0 || !signature_check(key, data, 10, signature));
    }
}

int main() {
    test_hash();
    test_cipher();
    test_x25519();
    test_signatures();
    printf("encryption: all tests passed\n");
    return 0;
}
