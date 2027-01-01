#include "unpack.h"
#include "fat_parts.h"
#include "string.h"

// Unpacks Zstandard, which Btrfs uses (RFC 8878). The data is made of blocks. A packed one has
// all its letters first, and then steps: "copy 5 letters, then go 20 back and copy 7". Both are
// written in few bits, and from the end to the start.
//
// Everything is unpacked at once, so what the steps go back to is always in the output.

#define FRAME_MAGIC 0xFD2FB528
#define MOST_BLOCK_SIZE (128 * 1024)

#define MOST_LETTER_BITS 11
#define MOST_LETTERS 256

#define MOST_STATE_BITS 9
#define MOST_STATES (1 << MOST_STATE_BITS)
#define MOST_CODES 53

// ---- Bits, read from the end ----

struct Bits {
    const uint8_t* data;
    size_t size;
    int64_t left; // below 0 if more were used than there are
};

static int highest_bit(uint32_t value) {
    return 31 - __builtin_clz(value);
}

// The last byte has an extra bit that shows where they end.
static bool start_bits(struct Bits* bits, const uint8_t* data, size_t size) {
    if (size == 0 || data[size - 1] == 0) {
        return false;
    }
    bits->data = data;
    bits->size = size;
    bits->left = (int64_t) (size - 1) * 8 + highest_bit(data[size - 1]);
    return true;
}

// Look at the next ones without using them, at most 32. Missing ones are zeros.
static uint32_t look(const struct Bits* bits, int count) {
    int64_t start = bits->left - count;
    int missing = 0;
    uint64_t value = 0;

    if (count == 0 || bits->left <= 0) {
        return 0;
    }
    if (start < 0) {
        missing = -start;
        start = 0;
    }
    size_t place = start / 8;
    for (size_t i = 0; i < 5 && place + i < bits->size; i++) {
        value |= (uint64_t) bits->data[place + i] << i * 8;
    }
    value = value >> start % 8 & ((1ull << (count - missing)) - 1);
    return value << missing;
}

static uint32_t take(struct Bits* bits, int count) {
    uint32_t value = look(bits, count);

    bits->left -= count;
    return value;
}

// ---- Codes with states ----
// The state says which code comes next, and how many bits make the next state.

struct State {
    uint8_t code;
    uint8_t num_bits;
    uint16_t base;
};

struct States {
    struct State list[MOST_STATES];
    int num_bits; // of the first state
    bool is_known;
};

// Make the states from how often each code comes. -1 means less than once.
static bool make_states(struct States* states, const int16_t* counts, int num_codes, int num_bits) {
    uint16_t next[MOST_LETTERS];
    uint32_t size = 1u << num_bits;
    uint32_t end = size;
    uint32_t step = (size >> 1) + (size >> 3) + 3;
    uint32_t place = 0;

    states->is_known = false;
    for (int i = 0; i < num_codes; i++) {
        next[i] = counts[i] == -1 ? 1 : counts[i];
        if (counts[i] == -1) {
            states->list[--end].code = i;
        }
    }
    for (int i = 0; i < num_codes; i++) {
        for (int j = 0; j < counts[i]; j++) {
            states->list[place].code = i;
            do {
                place = (place + step) & (size - 1);
            } while (place >= end);
        }
    }
    if (place != 0) {
        return false;
    }
    for (uint32_t i = 0; i < size; i++) {
        uint32_t number = next[states->list[i].code]++;
        int bits = num_bits - highest_bit(number);

        states->list[i].num_bits = bits;
        states->list[i].base = (number << bits) - size;
    }
    states->num_bits = num_bits;
    states->is_known = true;
    return true;
}

// Read how often each code comes. These bits are in the normal order. Used is how many bytes.
static bool read_states(struct States* states, const uint8_t* data, size_t size, int most_codes, int most_bits, size_t* used) {
    int16_t counts[MOST_LETTERS] = { 0 };
    size_t position = 4; // in bits
    int num_codes = 0;

    if (size == 0) {
        return false;
    }
    int num_bits = (data[0] & 15) + 5;
    if (num_bits > most_bits) {
        return false;
    }

    int32_t left = 1 << num_bits;
    while (left > 0) {
        uint32_t value = 0;
        int width = highest_bit(left + 1) + 1;

        if (num_codes >= most_codes || position / 8 >= size) {
            return false;
        }
        for (size_t i = 0; i < 4 && position / 8 + i < size; i++) {
            value |= (uint32_t) data[position / 8 + i] << i * 8;
        }
        value = value >> position % 8 & ((1u << width) - 1);

        // small values take one bit less
        uint32_t low = value & ((1u << (width - 1)) - 1);
        uint32_t spare = (1u << width) - 1 - (left + 1);
        position += width;
        if (low < spare) {
            value = low;
            position--;
        } else if (value >= 1u << (width - 1)) {
            value -= spare;
        }

        int count = (int) value - 1;
        left -= count < 0 ? 1 : count;
        counts[num_codes++] = count;
        if (count == 0) {
            uint32_t more;

            do {
                if (position / 8 >= size) {
                    return false;
                }
                more = (data[position / 8] | (position / 8 + 1 < size ? data[position / 8 + 1] << 8 : 0)) >> position % 8 & 3;
                position += 2;
                num_codes += more;
            } while (more == 3);
        }
    }
    *used = (position + 7) / 8;
    return left == 0 && num_codes <= most_codes && *used <= size && make_states(states, counts, num_codes, num_bits);
}

static uint8_t next_code(struct Bits* bits, const struct States* states, uint32_t* state) {
    const struct State* now = &states->list[*state];

    *state = now->base + take(bits, now->num_bits);
    return now->code;
}

// ---- Everything that stays from one block to the next ----

struct Letter {
    uint8_t letter;
    uint8_t num_bits;
};

static struct {
    struct Letter codes[1 << MOST_LETTER_BITS];
    int code_bits; // 0 if there are none yet
    struct States lengths; // how many letters
    struct States backs;
    struct States copies; // how much to copy from before
    struct States weights; // only for reading the codes of letters
    uint32_t last_backs[3];
    uint8_t letters[MOST_BLOCK_SIZE];
} work;

// ---- Letters ----

// The codes follow from a weight for each letter. A higher one means fewer bits.
static bool make_letter_codes(uint8_t* weights, int count) {
    uint32_t sum = 0;
    uint32_t place = 0;

    for (int i = 0; i < count; i++) {
        if (weights[i] > MOST_LETTER_BITS) {
            return false;
        }
        sum += weights[i] > 0 ? 1u << (weights[i] - 1) : 0;
    }
    if (sum == 0 || count >= MOST_LETTERS) {
        return false;
    }

    // the last weight isn't stored, since it must fill what is left
    int num_bits = highest_bit(sum) + 1;
    uint32_t left = (1u << num_bits) - sum;
    if (num_bits > MOST_LETTER_BITS || (left & (left - 1)) != 0) {
        return false;
    }
    weights[count++] = highest_bit(left) + 1;

    for (int weight = 1; weight <= num_bits; weight++) {
        for (int i = 0; i < count; i++) {
            if (weights[i] == weight) {
                for (uint32_t j = 0; j < 1u << (weight - 1); j++) {
                    work.codes[place++] = (struct Letter) { i, num_bits + 1 - weight };
                }
            }
        }
    }
    work.code_bits = num_bits;
    return true;
}

static bool read_letter_codes(const uint8_t* data, size_t size, size_t* used) {
    uint8_t weights[MOST_LETTERS] = { 0 };
    int count = 0;

    work.code_bits = 0;
    if (size == 0) {
        return false;
    }
    if (data[0] >= 128) {
        count = data[0] - 127;
        *used = 1 + (count + 1) / 2;
        if (*used > size) {
            return false;
        }
        for (int i = 0; i < count; i++) {
            weights[i] = i % 2 == 0 ? data[1 + i / 2] >> 4 : data[1 + i / 2] & 15;
        }
        return make_letter_codes(weights, count);
    }

    struct Bits bits;
    size_t table;
    *used = 1 + data[0];
    if (*used > size || !read_states(&work.weights, data + 1, data[0], MOST_LETTER_BITS + 2, 6, &table)
        || !start_bits(&bits, data + 1 + table, data[0] - table)) {
        return false;
    }
    uint32_t states[2];
    states[0] = take(&bits, work.weights.num_bits);
    states[1] = take(&bits, work.weights.num_bits);
    if (bits.left < 0) {
        return false;
    }
    // two states take turns. When the bits are used up, the other one still has a code.
    for (int turn = 0;; turn ^= 1) {
        if (count >= MOST_LETTERS - 2) {
            return false;
        }
        weights[count++] = next_code(&bits, &work.weights, &states[turn]);
        if (bits.left < 0) {
            weights[count++] = work.weights.list[states[turn ^ 1]].code;
            return make_letter_codes(weights, count);
        }
    }
}

static bool read_letters(const uint8_t* data, size_t size, uint8_t* to, size_t count) {
    struct Bits bits;

    if (!start_bits(&bits, data, size)) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        struct Letter code = work.codes[look(&bits, work.code_bits)];

        to[i] = code.letter;
        bits.left -= code.num_bits;
        if (bits.left < 0) {
            return false;
        }
    }
    return bits.left == 0;
}

// The first part of a block: all its letters.
static bool read_all_letters(const uint8_t* data, size_t size, size_t* used, size_t* count) {
    uint32_t kind = data[0] & 3;
    uint32_t format = data[0] >> 2 & 3;
    uint64_t header = 0;

    for (size_t i = 0; i < 5 && i < size; i++) {
        header |= (uint64_t) data[i] << i * 8;
    }

    if (kind < 2) { // as they are, or one that is repeated
        size_t start = format == 1 ? 2 : format == 3 ? 3 : 1;

        *count = format == 1 ? header >> 4 & 0xFFF : format == 3 ? header >> 4 & 0xFFFFF : header >> 3 & 0x1F;
        *used = start + (kind == 0 ? *count : 1);
        if (*count > MOST_BLOCK_SIZE || *used > size) {
            return false;
        }
        if (kind == 0) {
            memcpy(work.letters, data + start, *count);
        } else {
            memset(work.letters, data[start], *count);
        }
        return true;
    }

    int width = format < 2 ? 10 : format == 2 ? 14 : 18;
    size_t start = format < 2 ? 3 : format + 2;
    *count = header >> 4 & ((1u << width) - 1);
    size_t packed = header >> (4 + width) & ((1u << width) - 1);
    *used = start + packed;
    if (*count > MOST_BLOCK_SIZE || *used > size) {
        return false;
    }

    const uint8_t* from = data + start;
    if (kind == 2) {
        size_t table;

        if (!read_letter_codes(from, packed, &table)) {
            return false;
        }
        from += table;
        packed -= table;
    }
    if (work.code_bits == 0) {
        return false;
    }
    if (format == 0) {
        return read_letters(from, packed, work.letters, *count);
    }

    // four parts, and the sizes of the first three
    size_t each = (*count + 3) / 4;
    size_t position = 6;
    if (packed < 6 || each * 3 > *count) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        size_t length = i < 3 ? (size_t) get16(from + i * 2) : packed - position;

        if (length > packed - position || !read_letters(from + position, length, work.letters + i * each, i < 3 ? each : *count - 3 * each)) {
            return false;
        }
        position += length;
    }
    return true;
}

// ---- Steps ----

static const int16_t normal_lengths[36] = { 4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1 };
static const int16_t normal_backs[29] = { 1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1 };
static const int16_t normal_copies[MOST_CODES] = { 1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1 };

// What the codes after 15 and 31 mean: a number, and how many bits to add to it
static const uint32_t length_bases[20] = { 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536 };
static const uint8_t length_bits[20] = { 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static const uint32_t copy_bases[21] = { 35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539 };
static const uint8_t copy_bits[21] = { 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };

// Get the states for one of the three things in a step, in one of four ways.
static bool choose_states(struct States* states, int way, const int16_t* normal, int num_normal, int normal_num_bits, int most_codes, int most_bits,
    const uint8_t* data, size_t size, size_t* position) {
    size_t used = 0;

    switch (way) {
        case 0:
            return make_states(states, normal, num_normal, normal_num_bits);
        case 1: // always the same
            if (*position >= size || data[*position] >= most_codes) {
                return false;
            }
            states->list[0] = (struct State) { data[(*position)++], 0, 0 };
            states->num_bits = 0;
            states->is_known = true;
            return true;
        case 2:
            if (!read_states(states, data + *position, size - *position, most_codes, most_bits, &used)) {
                return false;
            }
            *position += used;
            return true;
        default:
            return states->is_known; // the same as in the block before
    }
}

// How far to go back. Small numbers mean one of the last three, which is often right.
static uint32_t find_back(uint32_t value, bool has_letters) {
    uint32_t* last = work.last_backs;
    uint32_t back;

    if (value > 3) {
        back = value - 3;
    } else {
        value -= has_letters;
        if (value == 0) {
            return last[0];
        }
        back = value < 3 ? last[value] : last[0] - 1;
        if (value == 1) {
            last[1] = last[0];
            last[0] = back;
            return back;
        }
    }
    last[2] = last[1];
    last[1] = last[0];
    last[0] = back;
    return back;
}

static bool follow_steps(const uint8_t* data, size_t size, size_t num_letters, uint8_t* to, size_t to_size, size_t* done) {
    size_t position = 1;
    size_t used = 0; // letters
    uint32_t count;

    if (size == 0) {
        return false;
    }
    count = data[0];
    if (count >= 128) {
        if (size < 3) {
            return false;
        }
        count = count < 255 ? ((count - 128) << 8) + data[1] : get16(data + 1) + 0x7F00u;
        position = data[0] < 255 ? 2 : 3;
    }

    if (count > 0) {
        struct Bits bits;

        if (position >= size) {
            return false;
        }
        uint8_t ways = data[position++];
        if (!choose_states(&work.lengths, ways >> 6, normal_lengths, 36, 6, 36, 9, data, size, &position)
            || !choose_states(&work.backs, ways >> 4 & 3, normal_backs, 29, 5, 32, 8, data, size, &position)
            || !choose_states(&work.copies, ways >> 2 & 3, normal_copies, MOST_CODES, 6, MOST_CODES, 9, data, size, &position)
            || !start_bits(&bits, data + position, size - position)) {
            return false;
        }
        uint32_t length_state = take(&bits, work.lengths.num_bits);
        uint32_t back_state = take(&bits, work.backs.num_bits);
        uint32_t copy_state = take(&bits, work.copies.num_bits);

        for (uint32_t i = 0; i < count; i++) {
            uint32_t length = work.lengths.list[length_state].code;
            uint32_t back_code = work.backs.list[back_state].code;
            uint32_t copy = work.copies.list[copy_state].code;

            if (back_code > 31) {
                return false;
            }
            uint32_t back = (1u << back_code) + take(&bits, back_code);
            copy = copy < 32 ? copy + 3 : copy_bases[copy - 32] + take(&bits, copy_bits[copy - 32]);
            length = length < 16 ? length : length_bases[length - 16] + take(&bits, length_bits[length - 16]);
            back = find_back(back, length > 0);
            if (i + 1 < count) {
                next_code(&bits, &work.lengths, &length_state);
                next_code(&bits, &work.copies, &copy_state);
                next_code(&bits, &work.backs, &back_state);
            }

            if (bits.left < 0 || length > num_letters - used || length > to_size - *done) {
                return false;
            }
            memcpy(to + *done, work.letters + used, length);
            used += length;
            *done += length;
            if (back == 0 || back > *done || copy > to_size - *done) {
                return false;
            }
            for (; copy > 0; copy--) {
                to[*done] = to[*done - back];
                (*done)++;
            }
        }
        if (bits.left != 0) {
            return false;
        }
    }

    // the letters that are left come at the end
    if (num_letters - used > to_size - *done) {
        return false;
    }
    memcpy(to + *done, work.letters + used, num_letters - used);
    *done += num_letters - used;
    return true;
}

bool unpack_zstd(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done) {
    static const uint8_t name_sizes[4] = { 0, 1, 2, 4 };
    static const uint8_t length_sizes[4] = { 0, 2, 4, 8 };
    bool is_last = false;

    *done = 0;
    if (size < 6 || get32(data) != FRAME_MAGIC || (data[4] & 8) != 0) {
        return false;
    }
    // skip what is only needed for reading it in parts
    bool is_single = data[4] & 0x20;
    size_t position = 5 + !is_single + name_sizes[data[4] & 3] + length_sizes[data[4] >> 6] + (is_single && data[4] >> 6 == 0);

    work.code_bits = 0;
    work.lengths.is_known = false;
    work.backs.is_known = false;
    work.copies.is_known = false;
    work.last_backs[0] = 1;
    work.last_backs[1] = 4;
    work.last_backs[2] = 8;

    while (!is_last) {
        if (position > size || size - position < 3) {
            return false;
        }
        uint32_t header = get16(data + position) | (uint32_t) data[position + 2] << 16;
        uint32_t kind = header >> 1 & 3;
        size_t length = header >> 3;
        size_t packed = kind == 1 ? 1 : length;

        is_last = header & 1;
        position += 3;
        if (kind == 3 || packed > size - position) {
            return false;
        }
        if (kind < 2) { // as it is, or one byte that is repeated
            if (length > to_size - *done) {
                return false;
            }
            if (kind == 0) {
                memcpy(to + *done, data + position, length);
            } else {
                memset(to + *done, data[position], length);
            }
            *done += length;
        } else {
            size_t used;
            size_t num_letters;

            if (packed == 0 || !read_all_letters(data + position, packed, &used, &num_letters)
                || !follow_steps(data + position + used, packed - used, num_letters, to, to_size, done)) {
                return false;
            }
        }
        position += packed;
    }
    return true;
}
