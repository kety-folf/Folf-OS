#include "x25519.h"
#include "number25519.h"
#include "string.h"

#pragma GCC optimize("O2")

// The steps and names are those of RFC 7748, section 5.
void x25519_secret(const uint8_t private_key[X25519_SIZE], const uint8_t their_public_key[X25519_SIZE], uint8_t secret[X25519_SIZE]) {
    uint8_t k[X25519_SIZE];
    Number x1, x2 = { 1 }, z2 = { 0 }, x3, z3 = { 1 };
    Number a, aa, b, bb, e, c, d, da, cb, t;
    uint64_t last_bit = 0;

    memcpy(k, private_key, sizeof(k));
    k[0] &= 248;
    k[31] = (k[31] & 127) | 64;
    number_read(x1, their_public_key);
    memcpy(x3, x1, sizeof(x3));

    for (int i = 254; i >= 0; i--) {
        uint64_t bit = k[i / 8] >> (i % 8) & 1;

        number_swap(x2, x3, bit ^ last_bit);
        number_swap(z2, z3, bit ^ last_bit);
        last_bit = bit;

        number_add(a, x2, z2);
        number_multiply(aa, a, a);
        number_subtract(b, x2, z2);
        number_multiply(bb, b, b);
        number_subtract(e, aa, bb);
        number_add(c, x3, z3);
        number_subtract(d, x3, z3);
        number_multiply(da, d, a);
        number_multiply(cb, c, b);

        number_add(t, da, cb);
        number_multiply(x3, t, t);
        number_subtract(t, da, cb);
        number_multiply(t, t, t);
        number_multiply(z3, x1, t);
        number_multiply(x2, aa, bb);
        number_multiply_small(t, e, 121665);
        number_add(t, aa, t);
        number_multiply(z2, e, t);
    }
    number_swap(x2, x3, last_bit);
    number_swap(z2, z3, last_bit);

    number_invert(z2, z2);
    number_multiply(x2, x2, z2);
    number_write(secret, x2);
    memset(k, 0, sizeof(k));
}

void x25519_public_key(const uint8_t private_key[X25519_SIZE], uint8_t public_key[X25519_SIZE]) {
    static const uint8_t start[X25519_SIZE] = { 9 };

    x25519_secret(private_key, start, public_key);
}
