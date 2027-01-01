#include "xz.h"

// Each file has blocks, and then an index with their sizes. In a block is LZMA2: pieces
// that are packed with LZMA, or not at all. LZMA writes single bytes, and copies of what
// came before. Every decision is one bit, which takes less room the better it was guessed.

#pragma GCC optimize("O2")

#define HEADER_SIZE 12 // and also of the end
#define LZMA2 0x21

#define NUM_STATES 12
#define TOP (1u << 24)
#define HALF 1024 // a guess that both are as likely
#define GUESS_BITS 11
#define LEARN_BITS 5
#define MIN_LENGTH 2

struct Lengths {
    uint16_t is_long;
    uint16_t is_very_long;
    uint16_t low[16][8];
    uint16_t middle[16][8];
    uint16_t high[256];
};

struct Lzma {
    const uint8_t* data;
    const uint8_t* end;
    uint32_t range;
    uint32_t code;
    bool is_bad;

    uint8_t* to;
    size_t position;
    size_t to_size;
    size_t start; // copies can't be from before this

    uint32_t state; // what the last few things were
    uint32_t distances[4]; // the last ones, minus 1
    uint32_t literal_bits; // these three are settings of the file
    uint32_t literal_place_mask;
    uint32_t place_mask;

    // the guesses
    uint16_t is_match[NUM_STATES][16];
    uint16_t is_repeat[NUM_STATES];
    uint16_t is_not_last[NUM_STATES];
    uint16_t is_long_repeat[NUM_STATES][16];
    uint16_t is_not_second[NUM_STATES];
    uint16_t is_fourth[NUM_STATES];
    uint16_t slots[4][64];
    uint16_t special[128];
    uint16_t align[16];
    struct Lengths lengths;
    struct Lengths repeat_lengths;
    uint16_t literals[16][0x300];
};

static struct Lzma lzma;

// ---- Single bits ----

static inline void read_more(struct Lzma* l) {
    if (l->range < TOP) {
        if (l->data == l->end) {
            l->is_bad = true;
            l->range = UINT32_MAX;
            return;
        }
        l->range <<= 8;
        l->code = l->code << 8 | *l->data++;
    }
}

static inline uint32_t read_bit(struct Lzma* l, uint16_t* guess) {
    read_more(l);
    uint32_t border = (l->range >> GUESS_BITS) * *guess;

    if (l->code < border) {
        l->range = border;
        *guess += ((1 << GUESS_BITS) - *guess) >> LEARN_BITS;
        return 0;
    }
    l->range -= border;
    l->code -= border;
    *guess -= *guess >> LEARN_BITS;
    return 1;
}

static uint32_t read_number_bits(struct Lzma* l, uint16_t* guesses, int bits) {
    uint32_t number = 1;

    for (int i = 0; i < bits; i++) {
        number = number << 1 | read_bit(l, &guesses[number]);
    }
    return number - (1u << bits);
}

// The lowest bit first
static uint32_t read_reversed(struct Lzma* l, uint16_t* guesses, int bits) {
    uint32_t place = 1;
    uint32_t number = 0;

    for (int i = 0; i < bits; i++) {
        uint32_t bit = read_bit(l, &guesses[place]);

        place = place << 1 | bit;
        number |= bit << i;
    }
    return number;
}

static uint32_t read_plain(struct Lzma* l, int bits) {
    uint32_t number = 0;

    for (int i = 0; i < bits; i++) {
        read_more(l);
        l->range >>= 1;
        uint32_t bit = l->code >= l->range;
        l->code -= bit ? l->range : 0;
        number = number << 1 | bit;
    }
    return number;
}

// ---- LZMA ----

static void reset_guesses(uint16_t* guesses, size_t size) {
    for (size_t i = 0; i < size / sizeof(uint16_t); i++) {
        guesses[i] = HALF;
    }
}

static void reset_state(struct Lzma* l) {
    l->state = 0;
    memset(l->distances, 0, sizeof(l->distances));
    reset_guesses(&l->is_match[0][0], sizeof(*l) - offsetof(struct Lzma, is_match));
}

static bool use_settings(struct Lzma* l, uint8_t settings) {
    uint32_t literal_place_bits = settings / 9 % 5;

    l->literal_bits = settings % 9;
    l->literal_place_mask = (1u << literal_place_bits) - 1;
    l->place_mask = (1u << settings / 45) - 1;
    return settings < 225 && l->literal_bits + literal_place_bits <= 4;
}

static uint32_t read_length(struct Lzma* l, struct Lengths* lengths, uint32_t place) {
    if (!read_bit(l, &lengths->is_long)) {
        return MIN_LENGTH + read_number_bits(l, lengths->low[place], 3);
    }
    if (!read_bit(l, &lengths->is_very_long)) {
        return MIN_LENGTH + 8 + read_number_bits(l, lengths->middle[place], 3);
    }
    return MIN_LENGTH + 16 + read_number_bits(l, lengths->high, 8);
}

static uint32_t read_distance(struct Lzma* l, uint32_t length) {
    uint32_t group = length - MIN_LENGTH < 3 ? length - MIN_LENGTH : 3;
    uint32_t slot = read_number_bits(l, l->slots[group], 6);
    int bits = (int) (slot >> 1) - 1;

    if (slot < 4) {
        return slot;
    }
    uint32_t distance = (2 | (slot & 1)) << bits;
    if (slot < 14) {
        // the guesses of each slot are after those of the one before
        return distance + read_reversed(l, l->special + distance - slot, bits);
    }
    distance += read_plain(l, bits - 4) << 4;
    return distance + read_reversed(l, l->align, 4);
}

static void read_literal(struct Lzma* l) {
    uint32_t before = l->position > l->start ? l->to[l->position - 1] : 0;
    uint32_t place = (uint32_t) (l->position - l->start) & l->literal_place_mask;
    uint16_t* guesses = l->literals[(place << l->literal_bits) + (before >> (8 - l->literal_bits))];
    uint32_t number = 1;

    if (l->state >= 7) {
        // after a copy, the byte that would have been next helps to guess
        uint32_t other = l->to[l->position - l->distances[0] - 1];

        while (number < 0x100) {
            uint32_t other_bit = other >> 7 & 1;
            uint32_t bit = read_bit(l, &guesses[((1 + other_bit) << 8) + number]);

            other <<= 1;
            number = number << 1 | bit;
            if (bit != other_bit) {
                break;
            }
        }
    }
    while (number < 0x100) {
        number = number << 1 | read_bit(l, &guesses[number]);
    }
    l->to[l->position++] = number;
    l->state = l->state < 4 ? 0 : l->state < 10 ? l->state - 3 : l->state - 6;
}

// Use one of the last distances again, and make it the last one.
static void repeat_distance(struct Lzma* l, int which) {
    uint32_t distance = l->distances[which];

    for (int i = which; i > 0; i--) {
        l->distances[i] = l->distances[i - 1];
    }
    l->distances[0] = distance;
}

static bool copy(struct Lzma* l, size_t length, size_t end) {
    size_t distance = (size_t) l->distances[0] + 1;

    if (distance > l->position - l->start || length > end - l->position) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        l->to[l->position + i] = l->to[l->position + i - distance]; // they can overlap
    }
    l->position += length;
    return true;
}

static bool unpack_until(struct Lzma* l, size_t end) {
    while (l->position < end && !l->is_bad) {
        uint32_t place = (uint32_t) (l->position - l->start) & l->place_mask;
        uint32_t length;

        if (!read_bit(l, &l->is_match[l->state][place])) {
            read_literal(l);
            continue;
        }
        if (!read_bit(l, &l->is_repeat[l->state])) {
            length = read_length(l, &l->lengths, place);
            repeat_distance(l, 3);
            l->distances[0] = read_distance(l, length);
            l->state = l->state < 7 ? 7 : 10;
        } else {
            if (!read_bit(l, &l->is_not_last[l->state])) {
                if (!read_bit(l, &l->is_long_repeat[l->state][place])) {
                    l->state = l->state < 7 ? 9 : 11;
                    if (!copy(l, 1, end)) {
                        return false;
                    }
                    continue;
                }
            } else {
                repeat_distance(l, !read_bit(l, &l->is_not_second[l->state]) ? 1 : 2 + read_bit(l, &l->is_fourth[l->state]));
            }
            length = read_length(l, &l->repeat_lengths, place);
            l->state = l->state < 7 ? 8 : 11;
        }
        if (!copy(l, length, end)) {
            return false;
        }
    }
    read_more(l);
    return !l->is_bad;
}

// ---- LZMA2 ----

static bool unpack_pieces(struct Lzma* l, const uint8_t** data, const uint8_t* end) {
    const uint8_t* at = *data;
    bool has_start = false;
    bool has_state = false;

    while (at < end && *at != 0) {
        uint8_t kind = *at;
        bool is_packed = kind >= 0x80;
        int reset = is_packed ? kind >> 5 & 3 : kind == 1 ? 3 : 0;
        size_t header_size = !is_packed ? 3 : reset >= 2 ? 6 : 5;

        if ((size_t) (end - at) < header_size || (!is_packed && kind > 2)) {
            return false;
        }
        size_t size = (is_packed ? (size_t) (kind & 0x1F) << 16 : 0) + (at[1] << 8 | at[2]) + 1;
        size_t packed_size = is_packed ? (size_t) (at[3] << 8 | at[4]) + 1 : size;

        if (reset == 3) {
            l->start = l->position;
            has_start = true;
        }
        if (is_packed && reset >= 2) {
            if (!use_settings(l, at[5])) {
                return false;
            }
            has_state = true;
        }
        at += header_size;
        if (!has_start || (is_packed && !has_state) || packed_size > (size_t) (end - at) || size > l->to_size - l->position) {
            return false;
        }

        if (!is_packed) {
            memcpy(l->to + l->position, at, size);
            l->position += size;
            l->state = 0;
        } else {
            if (reset >= 1) {
                reset_state(l);
            }
            if (packed_size < 5 || at[0] != 0) {
                return false;
            }
            l->code = (uint32_t) at[1] << 24 | at[2] << 16 | at[3] << 8 | at[4];
            l->range = UINT32_MAX;
            l->data = at + 5;
            l->end = at + packed_size;
            l->is_bad = false;
            if (!unpack_until(l, l->position + size) || l->data != l->end || l->code != 0) {
                return false;
            }
        }
        at += packed_size;
    }
    if (at == end) {
        return false;
    }
    *data = at + 1;
    return true;
}

// ---- The file ----

static const uint8_t magic[6] = { 0xFD, '7', 'z', 'X', 'Z', 0 };

// Numbers have 7 bits in each byte, and the last byte is below 128.
static bool read_size(const uint8_t** data, const uint8_t* end, uint64_t* number) {
    *number = 0;
    for (int shift = 0; shift < 63 && *data < end; shift += 7) {
        uint8_t byte = *(*data)++;

        *number |= (uint64_t) (byte & 0x7F) << shift;
        if (byte < 0x80) {
            return true;
        }
    }
    return false;
}

uint64_t xz_size(const uint8_t* data, size_t size) {
    if (size < 2 * HEADER_SIZE || memcmp(data, magic, sizeof(magic)) != 0 || data[size - 2] != 'Y' || data[size - 1] != 'Z') {
        return 0;
    }
    const uint8_t* end = data + size - HEADER_SIZE;
    uint32_t packed;
    memcpy(&packed, end + 4, sizeof(packed));
    uint64_t index_size = ((uint64_t) packed + 1) * 4;
    if (index_size > size - 2 * HEADER_SIZE) {
        return 0;
    }

    const uint8_t* at = end - index_size;
    uint64_t count;
    uint64_t total = 0;
    if (*at++ != 0 || !read_size(&at, end, &count)) {
        return 0;
    }
    for (uint64_t i = 0; i < count; i++) {
        uint64_t packed_size, unpacked_size;

        if (!read_size(&at, end, &packed_size) || !read_size(&at, end, &unpacked_size) || unpacked_size > UINT32_MAX) {
            return 0;
        }
        total += unpacked_size;
    }
    return total <= UINT32_MAX ? total : 0;
}

// Only LZMA2 alone is used in packages, so nothing else works here.
static bool skip_block_header(const uint8_t** data, const uint8_t* end) {
    const uint8_t* at = *data;
    size_t size = ((size_t) *at + 1) * 4;
    uint64_t number;

    if (size > (size_t) (end - at)) {
        return false;
    }
    *data = at + size;
    end = at + size - 4; // the rest is a checksum
    uint8_t flags = at[1];
    at += 2;
    if ((flags & 0x3F) != 0 || ((flags & 0x40) && !read_size(&at, end, &number)) || ((flags & 0x80) && !read_size(&at, end, &number))) {
        return false;
    }
    return at < end && *at == LZMA2;
}

bool xz_unpack(const uint8_t* data, size_t size, uint8_t* to, size_t to_size) {
    if (size < 2 * HEADER_SIZE || memcmp(data, magic, sizeof(magic)) != 0) {
        return false;
    }
    int check = data[7] & 15;
    size_t check_size = check == 0 ? 0 : 4u << (check - 1) / 3;
    const uint8_t* at = data + HEADER_SIZE;
    const uint8_t* end = data + size - HEADER_SIZE;

    lzma.to = to;
    lzma.to_size = to_size;
    lzma.position = 0;
    while (at < end && *at != 0) { // then comes the index
        if (!skip_block_header(&at, end) || !unpack_pieces(&lzma, &at, end)) {
            return false;
        }
        size_t rest = (4 - (at - data) % 4) % 4 + check_size;
        if (rest > (size_t) (end - at)) {
            return false;
        }
        at += rest;
    }
    return at < end && lzma.position == to_size;
}
