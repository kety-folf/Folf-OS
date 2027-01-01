#include "unpack.h"
#include "string.h"

// Two simple ways of packing. Both have letters, and pieces that were there before: "go 20 back
// and copy 7".

struct Output {
    uint8_t* to;
    size_t size;
    size_t done;
};

static bool copy_back(struct Output* output, size_t back, size_t length) {
    if (back == 0 || back > output->done || length > output->size - output->done) {
        return false;
    }
    for (; length > 0; length--) {
        output->to[output->done] = output->to[output->done - back];
        output->done++;
    }
    return true;
}

static bool copy_letters(struct Output* output, const uint8_t* data, size_t length) {
    if (length > output->size - output->done) {
        return false;
    }
    memcpy(output->to + output->done, data, length);
    output->done += length;
    return true;
}

// ---- LZNT1, for NTFS ----

#define CHUNK_SIZE 4096 // unpacked

static bool unpack_chunk(const uint8_t* data, size_t size, struct Output* output) {
    size_t start = output->done;
    size_t position = 0;

    while (position < size) {
        uint8_t kinds = data[position++]; // a bit for each of the next 8

        for (int i = 0; i < 8 && position < size; i++) {
            if (!(kinds >> i & 1)) {
                if (!copy_letters(output, data + position++, 1)) {
                    return false;
                }
                continue;
            }
            if (size - position < 2) {
                return false;
            }
            uint32_t both = data[position] | data[position + 1] << 8;
            uint32_t length_bits = 12;
            position += 2;

            // the further we are, the more bits say how far to go back
            for (size_t here = output->done - start; here > 16 && length_bits > 4; here = (here + 1) / 2) {
                length_bits--;
            }
            size_t back = (both >> length_bits) + 1;
            if (back > output->done - start || !copy_back(output, back, (both & ((1u << length_bits) - 1)) + 3)) {
                return false;
            }
        }
    }
    return output->done - start <= CHUNK_SIZE;
}

bool unpack_lznt1(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done) {
    struct Output output = { to, to_size, 0 };
    size_t position = 0;

    while (size - position >= 2 && output.done < to_size) {
        uint32_t header = data[position] | data[position + 1] << 8;
        size_t length = (header & 0xFFF) + 1;
        position += 2;

        if (header == 0) {
            break;
        }
        // only the last one can be shorter
        if (output.done % CHUNK_SIZE != 0) {
            size_t missing = CHUNK_SIZE - output.done % CHUNK_SIZE;
            if (missing > to_size - output.done) {
                return false;
            }
            memset(to + output.done, 0, missing);
            output.done += missing;
        }
        if (length > size - position
            || !(header & 0x8000 ? unpack_chunk(data + position, length, &output) : copy_letters(&output, data + position, length))) {
            return false;
        }
        position += length;
    }
    *done = output.done;
    return true;
}

// ---- LZO, for Btrfs ----

// A length that didn't fit: each 0 means 255 more.
static bool add_length(const uint8_t* data, size_t size, size_t* position, size_t* length) {
    while (*position < size && data[*position] == 0) {
        *length += 255;
        (*position)++;
    }
    if (*position >= size) {
        return false;
    }
    *length += data[(*position)++];
    return true;
}

bool unpack_lzo(const uint8_t* data, size_t size, uint8_t* to, size_t to_size, size_t* done) {
    struct Output output = { to, to_size, 0 };
    size_t position = 0;
    size_t letters = 0; // how many came right before: 0 to 3, or 4 for more

    if (size > 0 && data[0] > 17) {
        letters = data[0] - 17;
        position = 1;
        if (letters > size - position || !copy_letters(&output, data + position, letters)) {
            return false;
        }
        position += letters;
        letters = letters < 4 ? letters : 4;
    }

    while (position < size) {
        uint32_t code = data[position++];
        size_t length;
        size_t back;
        uint32_t next = code & 3;

        if (code < 16 && letters == 0) {
            length = code + 3;
            if (code == 0) {
                length += 15;
                if (!add_length(data, size, &position, &length)) {
                    return false;
                }
            }
            if (length > size - position || !copy_letters(&output, data + position, length)) {
                return false;
            }
            position += length;
            letters = 4;
            continue;
        }

        if (code < 16 || code >= 64) {
            if (position >= size) {
                return false;
            }
            if (code >= 64) {
                back = 1 + (code >> 2 & 7) + ((size_t) data[position] << 3);
                length = (code >> 5) + 1;
            } else {
                back = 1 + (code >> 2) + ((size_t) data[position] << 2) + (letters == 4 ? 2048 : 0);
                length = letters == 4 ? 3 : 2;
            }
            position++;
        } else {
            uint32_t most = code >= 32 ? 31 : 7;

            length = (code & most) + 2;
            if ((code & most) == 0) {
                length += most;
                if (!add_length(data, size, &position, &length)) {
                    return false;
                }
            }
            if (size - position < 2) {
                return false;
            }
            uint32_t both = data[position] | data[position + 1] << 8;
            position += 2;
            next = both & 3;
            back = both >> 2;
            if (code >= 32) {
                back++;
            } else {
                back += (code & 8) << 11;
                if (back == 0) {
                    *done = output.done;
                    return true; // the end
                }
                back += 0x4000;
            }
        }

        if (!copy_back(&output, back, length) || next > size - position || !copy_letters(&output, data + position, next)) {
            return false;
        }
        position += next;
        letters = next;
    }
    return false; // the end is missing
}
