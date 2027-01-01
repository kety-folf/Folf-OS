#include "inflate.h"

// Unpacks "deflate" data, like in PNG and zip files. It is made of blocks with
// letters, and with pieces that were there before: "go 20 back and copy 7". How
// these are written in bits is different for each block.

#define MAX_BITS 15
#define FAST_BITS 9

struct Codes {
    uint16_t fast[1 << FAST_BITS]; // symbol << 4 | length for short codes, or 0
    uint16_t counts[MAX_BITS + 1]; // how many codes have each length
    uint16_t symbols[288]; // in the order of their codes
};

struct Input {
    const uint8_t* data;
    size_t size;
    size_t position;
    uint64_t bits; // the next one is the lowest
    int num_bits;
    int num_missing; // bits that were asked for after the end
};

static void fill(struct Input* input) {
    while (input->num_bits <= 48) {
        if (input->position < input->size) {
            input->bits |= (uint64_t) input->data[input->position++] << input->num_bits;
        } else {
            input->num_missing += 8;
        }
        input->num_bits += 8;
    }
}

static uint32_t take_bits(struct Input* input, int count) {
    fill(input);
    uint32_t value = input->bits & ((1u << count) - 1);
    input->bits >>= count;
    input->num_bits -= count;
    return value;
}

// Were more bits used than there are?
static bool is_past_end(const struct Input* input) {
    return input->num_missing > input->num_bits;
}

// The codes follow from their lengths. False if these are impossible.
static bool make_codes(struct Codes* codes, const uint8_t* lengths, int count) {
    uint16_t places[MAX_BITS + 2];
    uint32_t next[MAX_BITS + 2];
    int left = 1;

    memset(codes, 0, sizeof(*codes));
    for (int i = 0; i < count; i++) {
        codes->counts[lengths[i]]++;
    }
    codes->counts[0] = 0;
    places[1] = 0;
    next[1] = 0;
    for (int length = 1; length <= MAX_BITS; length++) {
        left = left * 2 - codes->counts[length];
        if (left < 0) {
            return false;
        }
        places[length + 1] = places[length] + codes->counts[length];
        next[length + 1] = (next[length] + codes->counts[length]) << 1;
    }
    for (int i = 0; i < count; i++) {
        int length = lengths[i];

        if (length == 0) {
            continue;
        }
        codes->symbols[places[length]++] = i;
        uint32_t code = next[length]++;
        if (length <= FAST_BITS) {
            // the first bit of a code is the lowest in the input
            uint32_t turned = 0;
            for (int bit = 0; bit < length; bit++) {
                turned |= (code >> bit & 1) << (length - 1 - bit);
            }
            for (; turned < 1 << FAST_BITS; turned += 1 << length) {
                codes->fast[turned] = i << 4 | length;
            }
        }
    }
    return true;
}

static int read_symbol(struct Input* input, const struct Codes* codes) {
    fill(input);
    uint16_t fast = codes->fast[input->bits & ((1 << FAST_BITS) - 1)];

    if (fast != 0) {
        input->bits >>= fast & 15;
        input->num_bits -= fast & 15;
        return fast >> 4;
    }
    int code = 0;
    int first = 0;
    int place = 0;
    for (int length = 1; length <= MAX_BITS; length++) {
        code |= input->bits >> (length - 1) & 1;
        int count = codes->counts[length];

        if (code - first < count) {
            input->bits >>= length;
            input->num_bits -= length;
            return codes->symbols[place + code - first];
        }
        place += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static bool read_codes(struct Input* input, struct Codes* letters, struct Codes* distances) {
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint8_t lengths[320] = { 0 };
    int num_letters = take_bits(input, 5) + 257;
    int num_distances = take_bits(input, 5) + 1;
    int num_lengths = take_bits(input, 4) + 4;
    int done = 0;

    if (num_letters > 286 || num_distances > 30) {
        return false;
    }
    for (int i = 0; i < num_lengths; i++) {
        lengths[order[i]] = take_bits(input, 3);
    }
    if (!make_codes(letters, lengths, 19)) { // only for reading the lengths below
        return false;
    }
    memset(lengths, 0, sizeof(lengths));
    while (done < num_letters + num_distances) {
        int symbol = read_symbol(input, letters);
        uint8_t value = 0;
        int count = 1;

        if (symbol < 0 || (symbol == 16 && done == 0)) {
            return false;
        }
        if (symbol < 16) {
            value = symbol;
        } else if (symbol == 16) {
            value = lengths[done - 1];
            count = 3 + take_bits(input, 2);
        } else {
            count = symbol == 17 ? 3 + take_bits(input, 3) : 11 + take_bits(input, 7);
        }
        if (count > num_letters + num_distances - done) {
            return false;
        }
        while (count-- > 0) {
            lengths[done++] = value;
        }
    }
    return make_codes(letters, lengths, num_letters) && make_codes(distances, lengths + num_letters, num_distances);
}

static void use_normal_codes(struct Codes* letters, struct Codes* distances) {
    uint8_t lengths[288];

    for (int i = 0; i < 288; i++) {
        lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    }
    make_codes(letters, lengths, 288);
    memset(lengths, 5, 30);
    make_codes(distances, lengths, 30);
}

static bool copy_plain(struct Input* input, uint8_t* to, size_t to_size, size_t* done) {
    take_bits(input, input->num_bits % 8);
    uint32_t length = take_bits(input, 16);
    uint32_t check = take_bits(input, 16);

    if (length != (check ^ 0xFFFF) || length > to_size - *done) {
        return false;
    }
    for (; length > 0; length--) {
        to[(*done)++] = take_bits(input, 8);
    }
    return !is_past_end(input);
}

static bool copy_packed(struct Input* input, const struct Codes* letters, const struct Codes* distances, uint8_t* to, size_t to_size, size_t* done) {
    static const uint16_t lengths[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t length_bits[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const uint16_t backs[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577 };

    while (true) {
        int symbol = read_symbol(input, letters);

        if (symbol < 0 || is_past_end(input)) {
            return false;
        }
        if (symbol < 256) {
            if (*done == to_size) {
                return false;
            }
            to[(*done)++] = symbol;
            continue;
        }
        if (symbol == 256) {
            return true;
        }
        symbol -= 257;
        if (symbol >= 29) {
            return false;
        }
        size_t length = lengths[symbol] + take_bits(input, length_bits[symbol]);
        int place = read_symbol(input, distances);
        if (place < 0 || place >= 30) {
            return false;
        }
        size_t back = backs[place] + take_bits(input, place < 4 ? 0 : place / 2 - 1);
        if (back > *done || length > to_size - *done) {
            return false;
        }
        for (; length > 0; length--) {
            to[*done] = to[*done - back];
            (*done)++;
        }
    }
}

bool inflate_part(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* unpacked) {
    static struct Codes letters;
    static struct Codes distances;
    struct Input input = { .data = data, .size = size, .position = 2 };
    size_t done = 0;
    bool is_last = false;

    // the kind of packing, and no dictionary
    if (size < 2 || (data[0] & 15) != 8 || (data[1] & 32) != 0) {
        return false;
    }
    while (!is_last) {
        is_last = take_bits(&input, 1);
        uint32_t kind = take_bits(&input, 2);
        bool worked;

        if (kind == 0) {
            worked = copy_plain(&input, to, to_size, &done);
        } else if (kind == 1) {
            use_normal_codes(&letters, &distances);
            worked = copy_packed(&input, &letters, &distances, to, to_size, &done);
        } else {
            worked = kind == 2 && read_codes(&input, &letters, &distances)
                && copy_packed(&input, &letters, &distances, to, to_size, &done);
        }
        if (!worked) {
            return false;
        }
    }
    *unpacked = done;
    return true;
}

bool inflate(const uint8_t* data, size_t size, uint8_t* to, size_t to_size) {
    size_t done;

    return inflate_part(data, size, to, to_size, &done) && done == to_size;
}
