#include "signature.h"
#include "number25519.h"
#include "sha512.h"
#include "string.h"

// The steps and names are those of RFC 8032, section 5.1. Nothing here is
// secret, so it doesn't matter how long things take.

#pragma GCC optimize("O2")

// A point on the curve -x^2 + y^2 = 1 + d x^2 y^2. Really x is x / z, y is
// y / z, and t is x * y / z, to avoid dividing.
struct Point {
    Number x;
    Number y;
    Number z;
    Number t;
};

// Numbers that everyone uses, calculated once
static bool is_ready = false;
static Number zero = { 0 };
static Number one = { 1 };
static Number d;
static Number root; // of -1
static struct Point base;

// The base point can be reached in this many steps: 2^252 + ...
static const uint8_t order[NUMBER_SIZE] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10,
};

static bool is_same(const Number a, const Number b) {
    uint8_t first[NUMBER_SIZE];
    uint8_t second[NUMBER_SIZE];

    number_write(first, a);
    number_write(second, b);
    return memcmp(first, second, NUMBER_SIZE) == 0;
}

static bool is_odd(const Number a) {
    uint8_t data[NUMBER_SIZE];

    number_write(data, a);
    return data[0] & 1;
}

static void add_points(struct Point* result, const struct Point* p, const struct Point* q) {
    Number a, b, c, e, f, g, h, i;

    number_subtract(a, p->y, p->x);
    number_subtract(b, q->y, q->x);
    number_multiply(a, a, b);
    number_add(b, p->y, p->x);
    number_add(c, q->y, q->x);
    number_multiply(b, b, c);
    number_multiply(c, p->t, q->t);
    number_multiply(c, c, d);
    number_add(c, c, c);
    number_multiply(i, p->z, q->z);
    number_add(i, i, i);

    number_subtract(e, b, a);
    number_subtract(f, i, c);
    number_add(g, i, c);
    number_add(h, b, a);
    number_multiply(result->x, e, f);
    number_multiply(result->y, g, h);
    number_multiply(result->t, e, h);
    number_multiply(result->z, f, g);
}

// Points are stored as y, with the lowest bit of x at the very end. False if
// there is no such point.
static bool read_point(struct Point* point, const uint8_t data[NUMBER_SIZE]) {
    bool wants_odd = data[NUMBER_SIZE - 1] >> 7;
    uint8_t again[NUMBER_SIZE];
    Number u, v, v3, x, check;

    number_read(point->y, data);
    number_write(again, point->y);
    again[NUMBER_SIZE - 1] |= wants_odd << 7;
    if (memcmp(again, data, NUMBER_SIZE) != 0) {
        return false; // there must be only one way to write a point
    }

    // x^2 = u / v = (y^2 - 1) / (d y^2 + 1)
    number_multiply(v, point->y, point->y);
    number_subtract(u, v, one);
    number_multiply(v, v, d);
    number_add(v, v, one);

    // x = u v^3 (u v^7)^((p - 5) / 8)
    number_multiply(v3, v, v);
    number_multiply(v3, v3, v);
    number_multiply(x, v3, v3);
    number_multiply(x, x, v);
    number_multiply(x, x, u);
    number_power(x, x, 252, 1 << 1);
    number_multiply(x, x, v3);
    number_multiply(x, x, u);

    // this is right, or off by the root of -1, or there is no answer
    number_multiply(check, x, x);
    number_multiply(check, check, v);
    if (!is_same(check, u)) {
        number_multiply(x, x, root);
        number_multiply(check, x, x);
        number_multiply(check, check, v);
        if (!is_same(check, u)) {
            return false;
        }
    }

    if (is_odd(x) != wants_odd) {
        if (is_same(x, zero)) {
            return false;
        }
        number_subtract(x, zero, x);
    }
    number_multiply(point->x, x, one); // makes the parts small again
    memcpy(point->z, one, sizeof(Number));
    number_multiply(point->t, point->x, point->y);
    return true;
}

static void write_point(uint8_t data[NUMBER_SIZE], const struct Point* point) {
    Number inverse, x, y;

    number_invert(inverse, point->z);
    number_multiply(x, point->x, inverse);
    number_multiply(y, point->y, inverse);
    number_write(data, y);
    data[NUMBER_SIZE - 1] |= is_odd(x) << 7;
}

static void prepare() {
    uint8_t base_data[NUMBER_SIZE];
    Number a = { 121665 };
    Number b = { 121666 };
    Number two = { 2 };

    if (is_ready) {
        return;
    }

    // d = -121665 / 121666
    number_invert(b, b);
    number_multiply(d, a, b);
    number_subtract(d, zero, d);
    number_multiply(d, d, one);
    number_power(root, two, 253, 1 << 2); // 2^((p - 1) / 4)

    // y = 4 / 5
    memset(base_data, 0x66, sizeof(base_data));
    base_data[0] = 0x58;
    read_point(&base, base_data);
    is_ready = true;
}

static bool is_below_order(const uint8_t number[NUMBER_SIZE]) {
    for (int i = NUMBER_SIZE - 1; i >= 0; i--) {
        if (number[i] != order[i]) {
            return number[i] < order[i];
        }
    }

    return false;
}

bool signature_check(const uint8_t public_key[SIGNATURE_KEY_SIZE], const void* data, size_t size, const uint8_t signature[SIGNATURE_SIZE]) {
    const uint8_t* s = signature + NUMBER_SIZE;
    uint8_t k[SHA512_SIZE];
    uint8_t result[NUMBER_SIZE];
    struct Sha512 sha;
    struct Point key;
    struct Point sum = { .y = { 1 }, .z = { 1 } };

    prepare();
    if (!is_below_order(s) || !read_point(&key, public_key)) {
        return false;
    }

    sha512_start(&sha);
    sha512_add(&sha, signature, NUMBER_SIZE);
    sha512_add(&sha, public_key, SIGNATURE_KEY_SIZE);
    sha512_add(&sha, data, size);
    sha512_finish(&sha, k);

    // The first half must be s * base - k * key. Do both at once: double for
    // each bit, and add where the bit is 1.
    number_subtract(key.x, zero, key.x);
    number_subtract(key.t, zero, key.t);
    number_multiply(key.x, key.x, one);
    number_multiply(key.t, key.t, one);
    for (int i = 8 * SHA512_SIZE - 1; i >= 0; i--) {
        add_points(&sum, &sum, &sum);
        if (k[i / 8] >> (i % 8) & 1) {
            add_points(&sum, &sum, &key);
        }
        if (i < 8 * NUMBER_SIZE && (s[i / 8] >> (i % 8) & 1)) {
            add_points(&sum, &sum, &base);
        }
    }

    write_point(result, &sum);
    return memcmp(result, signature, NUMBER_SIZE) == 0;
}
