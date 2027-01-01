#include "picture.h"
#include "room.h"

// A JPEG picture is made of blocks of 8 x 8 pixels. Each block is stored as 64
// numbers that say how much there is of 64 patterns, from smooth to fine. The
// numbers come in one or more scans. "Progressive" files have many, which make
// the picture sharper and sharper.

#define MAX_PARTS 3 // brightness, and two for the color
#define FAST_BITS 9

struct Codes {
    uint16_t fast[1 << FAST_BITS]; // symbol << 4 | length for short codes, or 0
    int32_t ends[18]; // the first code that is too high for each length
    int32_t places[17]; // from a code to its place in symbols
    uint8_t symbols[256];
};

struct Part {
    int id;
    int wide; // blocks for each square of the picture that is stored together
    int high;
    int table;
    int smooth_codes;
    int fine_codes;
    int last_smooth; // that number is stored as a difference
    uint32_t columns; // blocks with pixels
    uint32_t rows;
    uint32_t row_length; // blocks in memory
    int16_t (*blocks)[64];
};

struct Jpeg {
    const uint8_t* data;
    size_t size;
    size_t position;
    uint32_t bits; // the next one is the highest
    int num_bits;
    int num_missing; // bits that were asked for after the end of a scan

    uint32_t width;
    uint32_t height;
    bool is_progressive;
    int num_parts;
    struct Part parts[MAX_PARTS];
    int most_wide;
    int most_high;
    uint32_t squares_across;
    uint32_t squares_down;
    uint16_t tables[4][64];
    struct Codes smooth_codes[4];
    struct Codes fine_codes[4];
    uint32_t restart; // squares between places to start again, or 0
    int turn; // how the camera was held, from 1 to 8
    int color_kind; // from Adobe programs, or -1

    // the scan that is being read
    int first; // which of the 64 numbers
    int last;
    int high_bit;
    int low_bit;
    uint32_t empty_blocks;
};

// From the order in the file (smooth first) to rows and columns
static const uint8_t order[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

static uint32_t get16(const uint8_t* data) {
    return data[0] << 8 | data[1];
}

// ---- Reading bits ----

static void fill(struct Jpeg* jpeg) {
    while (jpeg->num_bits <= 24) {
        uint8_t byte = 0;

        if (jpeg->position < jpeg->size && jpeg->data[jpeg->position] != 0xFF) {
            byte = jpeg->data[jpeg->position++];
        } else if (jpeg->position + 1 < jpeg->size && jpeg->data[jpeg->position + 1] == 0) {
            byte = 0xFF; // written as FF 00, because other bytes after FF mean something
            jpeg->position += 2;
        } else {
            jpeg->num_missing += 8;
        }
        jpeg->bits |= (uint32_t) byte << (24 - jpeg->num_bits);
        jpeg->num_bits += 8;
    }
}

static uint32_t take_bits(struct Jpeg* jpeg, int count) {
    if (count == 0) {
        return 0;
    }
    fill(jpeg);
    uint32_t value = jpeg->bits >> (32 - count);
    jpeg->bits <<= count;
    jpeg->num_bits -= count;
    return value;
}

static bool is_past_end(const struct Jpeg* jpeg) {
    return jpeg->num_missing > jpeg->num_bits;
}

static void forget_bits(struct Jpeg* jpeg) {
    jpeg->bits = 0;
    jpeg->num_bits = 0;
    jpeg->num_missing = 0;
}

static bool make_codes(struct Codes* codes, const uint8_t counts[16], const uint8_t* symbols, int num_symbols) {
    int32_t code = 0;
    int place = 0;

    memset(codes, 0, sizeof(*codes));
    memcpy(codes->symbols, symbols, num_symbols);
    for (int length = 1; length <= 16; length++) {
        codes->places[length] = place - code;
        for (int i = 0; i < counts[length - 1]; i++) {
            if (code >= 1 << length) {
                return false;
            }
            if (length <= FAST_BITS) {
                for (int rest = 0; rest < 1 << (FAST_BITS - length); rest++) {
                    codes->fast[code << (FAST_BITS - length) | rest] = codes->symbols[place] << 4 | length;
                }
            }
            code++;
            place++;
        }
        codes->ends[length] = code;
        code <<= 1;
    }
    return true;
}

static int read_symbol(struct Jpeg* jpeg, const struct Codes* codes) {
    fill(jpeg);
    uint16_t fast = codes->fast[jpeg->bits >> (32 - FAST_BITS)];

    if (fast != 0) {
        jpeg->bits <<= fast & 15;
        jpeg->num_bits -= fast & 15;
        return fast >> 4;
    }
    for (int length = FAST_BITS + 1; length <= 16; length++) {
        int32_t code = jpeg->bits >> (32 - length);

        if (code < codes->ends[length]) {
            jpeg->bits <<= length;
            jpeg->num_bits -= length;
            return codes->symbols[(codes->places[length] + code) & 255];
        }
    }
    jpeg->bits <<= 16; // damaged
    jpeg->num_bits -= 16;
    return 0;
}

// Numbers are stored with as few bits as they need. Low ones are negative.
static int read_value(struct Jpeg* jpeg, int count) {
    int value = take_bits(jpeg, count);

    return count > 0 && value < 1 << (count - 1) ? value - (1 << count) + 1 : value;
}

// ---- Reading blocks ----

static void read_smooth(struct Jpeg* jpeg, struct Part* part, int16_t* block) {
    int count = read_symbol(jpeg, &jpeg->smooth_codes[part->smooth_codes]);

    // the result is at most 16 bits in files that are right
    part->last_smooth = (int16_t) (part->last_smooth + read_value(jpeg, count < 16 ? count : 0));
    block[0] = (int16_t) (part->last_smooth * (1 << jpeg->low_bit));
}

static void read_fine(struct Jpeg* jpeg, const struct Part* part, int16_t* block) {
    if (jpeg->empty_blocks > 0) {
        jpeg->empty_blocks--;
        return;
    }
    for (int i = jpeg->first > 0 ? jpeg->first : 1; i <= jpeg->last; i++) {
        int symbol = read_symbol(jpeg, &jpeg->fine_codes[part->fine_codes]);
        int zeros = symbol >> 4;
        int count = symbol & 15;

        if (count == 0 && zeros < 15) {
            // the rest of this block is empty, and maybe more blocks
            jpeg->empty_blocks = jpeg->is_progressive ? (1u << zeros) + take_bits(jpeg, zeros) - 1 : 0;
            return;
        }
        i += zeros;
        if (count > 0) {
            int value = read_value(jpeg, count);
            if (i <= jpeg->last) {
                block[order[i]] = (int16_t) (value * (1 << jpeg->low_bit));
            }
        }
    }
}

// Add one more bit to a number that is there already.
static void improve(struct Jpeg* jpeg, int16_t* number) {
    int bit = 1 << jpeg->low_bit;

    if (take_bits(jpeg, 1) && (*number & bit) == 0) {
        *number = (int16_t) (*number + (*number > 0 ? bit : -bit));
    }
}

static void improve_fine(struct Jpeg* jpeg, const struct Part* part, int16_t* block) {
    int i = jpeg->first;

    while (jpeg->empty_blocks == 0 && i <= jpeg->last) {
        int symbol = read_symbol(jpeg, &jpeg->fine_codes[part->fine_codes]);
        int zeros = symbol >> 4;
        int value = 0;

        if ((symbol & 15) != 0) {
            value = take_bits(jpeg, 1) ? 1 << jpeg->low_bit : -(1 << jpeg->low_bit);
        } else if (zeros < 15) {
            jpeg->empty_blocks = (1u << zeros) + take_bits(jpeg, zeros);
            break;
        }
        // the new number comes after this many that are still zero
        for (; i <= jpeg->last; i++) {
            int16_t* number = &block[order[i]];

            if (*number != 0) {
                improve(jpeg, number);
            } else if (zeros-- == 0) {
                *number = value;
                i++;
                break;
            }
        }
    }
    if (jpeg->empty_blocks > 0) {
        for (; i <= jpeg->last; i++) {
            if (block[order[i]] != 0) {
                improve(jpeg, &block[order[i]]);
            }
        }
        jpeg->empty_blocks--;
    }
}

static void read_block(struct Jpeg* jpeg, struct Part* part, uint32_t column, uint32_t row) {
    int16_t* block = part->blocks[(uint64_t) row * part->row_length + column];

    if (!jpeg->is_progressive) {
        read_smooth(jpeg, part, block);
        read_fine(jpeg, part, block);
    } else if (jpeg->first == 0) {
        if (jpeg->high_bit == 0) {
            read_smooth(jpeg, part, block);
        } else if (take_bits(jpeg, 1)) {
            block[0] |= 1 << jpeg->low_bit;
        }
    } else if (jpeg->high_bit == 0) {
        read_fine(jpeg, part, block);
    } else {
        improve_fine(jpeg, part, block);
    }
}

static void start_again(struct Jpeg* jpeg) {
    forget_bits(jpeg);
    jpeg->empty_blocks = 0;
    for (int i = 0; i < jpeg->num_parts; i++) {
        jpeg->parts[i].last_smooth = 0;
    }
}

// A mark for starting again is FF D0 to FF D7.
static bool is_at_restart(const struct Jpeg* jpeg) {
    return jpeg->position + 1 < jpeg->size && jpeg->data[jpeg->position] == 0xFF && (jpeg->data[jpeg->position + 1] & 0xF8) == 0xD0;
}

static const char* read_scan(struct Jpeg* jpeg, const uint8_t* header, uint32_t length) {
    struct Part* parts[MAX_PARTS];
    int num_parts = length > 0 ? header[0] : 0;

    if (jpeg->num_parts == 0 || num_parts < 1 || num_parts > jpeg->num_parts || length < 4u + 2 * num_parts) {
        return PICTURE_DAMAGED;
    }
    for (int i = 0; i < num_parts; i++) {
        parts[i] = NULL;
        for (int j = 0; j < jpeg->num_parts; j++) {
            parts[i] = jpeg->parts[j].id == header[1 + 2 * i] ? &jpeg->parts[j] : parts[i];
        }
        if (parts[i] == NULL) {
            return PICTURE_DAMAGED;
        }
        parts[i]->smooth_codes = header[2 + 2 * i] >> 4 & 3;
        parts[i]->fine_codes = header[2 + 2 * i] & 3;
    }
    jpeg->first = jpeg->is_progressive ? header[1 + 2 * num_parts] : 0;
    jpeg->last = jpeg->is_progressive ? header[2 + 2 * num_parts] : 63;
    jpeg->high_bit = jpeg->is_progressive ? header[3 + 2 * num_parts] >> 4 : 0;
    jpeg->low_bit = jpeg->is_progressive ? header[3 + 2 * num_parts] & 15 : 0;
    if (jpeg->last > 63 || jpeg->first > jpeg->last || jpeg->low_bit > 13 || (jpeg->first > 0 && num_parts > 1)) {
        return PICTURE_DAMAGED;
    }

    // a scan with one part has only the blocks with pixels
    uint32_t across = num_parts == 1 ? parts[0]->columns : jpeg->squares_across;
    uint32_t down = num_parts == 1 ? parts[0]->rows : jpeg->squares_down;
    uint64_t total = (uint64_t) across * down;

    start_again(jpeg);
    for (uint64_t i = 0; i < total; i++) {
        uint32_t x = i % across;
        uint32_t y = i / across;

        if (jpeg->restart != 0 && i > 0 && i % jpeg->restart == 0) {
            start_again(jpeg);
            if (is_at_restart(jpeg)) {
                jpeg->position += 2;
            }
        }
        if (num_parts == 1) {
            read_block(jpeg, parts[0], x, y);
        } else {
            for (int j = 0; j < num_parts; j++) {
                for (int block = 0; block < parts[j]->wide * parts[j]->high; block++) {
                    read_block(jpeg, parts[j], x * parts[j]->wide + block % parts[j]->wide, y * parts[j]->high + block / parts[j]->wide);
                }
            }
        }
        // the file was cut off, or damaged. Show what there is.
        if (is_past_end(jpeg) && !is_at_restart(jpeg)) {
            break;
        }
    }
    forget_bits(jpeg);
    return NULL;
}

// ---- From numbers to pixels ----

static uint8_t to_byte(int64_t value) {
    return value < 0 ? 0 : value > 255 ? 255 : value;
}

#define FIXED(number) ((int64_t) ((number) * 4096 + ((number) < 0 ? -0.5 : 0.5)))

// Add 8 patterns together, in fixed point numbers of 1/4096. This is the usual
// way to do that with few multiplications. Adds start, and divides by 2^shift.
static void add_patterns(const int64_t* from, int step, int64_t* to, int64_t start, int shift) {
    int64_t z = (from[2 * step] + from[6 * step]) * FIXED(0.5411961);
    int64_t t2 = z + from[6 * step] * FIXED(-1.847759065);
    int64_t t3 = z + from[2 * step] * FIXED(0.765366865);
    int64_t t0 = (from[0] + from[4 * step]) * 4096;
    int64_t t1 = (from[0] - from[4 * step]) * 4096;
    int64_t even[4] = { t0 + t3 + start, t1 + t2 + start, t1 - t2 + start, t0 - t3 + start };

    t0 = from[7 * step];
    t1 = from[5 * step];
    t2 = from[3 * step];
    t3 = from[step];
    int64_t p5 = (t0 + t2 + t1 + t3) * FIXED(1.175875602);
    int64_t p1 = p5 + (t0 + t3) * FIXED(-0.899976223);
    int64_t p2 = p5 + (t1 + t2) * FIXED(-2.562915447);
    int64_t p3 = (t0 + t2) * FIXED(-1.961570560);
    int64_t p4 = (t1 + t3) * FIXED(-0.390180644);
    int64_t odd[4] = { t3 * FIXED(1.501321110) + p1 + p4, t2 * FIXED(3.072711026) + p2 + p3,
        t1 * FIXED(2.053119869) + p2 + p4, t0 * FIXED(0.298631336) + p1 + p3 };

    for (int i = 0; i < 4; i++) {
        to[i * step] = (even[i] + odd[i]) >> shift;
        to[(7 - i) * step] = (even[i] - odd[i]) >> shift;
    }
}

static void make_pixels(const int16_t block[64], const uint16_t table[64], uint8_t* to, uint32_t row) {
    int64_t numbers[64];
    int64_t rows[64];
    bool is_flat = true;

    for (int i = 1; i < 64 && is_flat; i++) {
        is_flat = block[i] == 0;
    }
    if (is_flat) {
        uint8_t color = to_byte((((int64_t) block[0] * table[0] + 4) >> 3) + 128);
        for (int y = 0; y < 8; y++) {
            memset(to + (uint64_t) y * row, color, 8);
        }
        return;
    }
    for (int i = 0; i < 64; i++) {
        numbers[i] = (int64_t) block[i] * table[i];
    }
    for (int x = 0; x < 8; x++) {
        add_patterns(numbers + x, 8, rows + x, 512, 10);
    }
    for (int y = 0; y < 8; y++) {
        int64_t line[8];

        add_patterns(rows + 8 * y, 1, line, 65536 + (128 << 17), 17);
        for (int x = 0; x < 8; x++) {
            to[(uint64_t) y * row + x] = to_byte(line[x]);
        }
    }
}

// Brightness and two color differences, to red, green and blue
static uint32_t to_color(int light, int blue, int red) {
    blue -= 128;
    red -= 128;
    return to_byte(light + ((91881 * red + 32768) >> 16)) << 16
        | to_byte(light - ((22554 * blue + 46802 * red + 32768) >> 16)) << 8
        | to_byte(light + ((116130 * blue + 32768) >> 16));
}

static const char* make_picture(struct Jpeg* jpeg, struct Picture* picture) {
    uint8_t* strips[MAX_PARTS]; // one row of squares
    uint32_t* pixels;
    int square_height = 8 * jpeg->most_high;

    const char* problem = picture_make(picture, jpeg->width, jpeg->height, &pixels);
    for (int i = 0; problem == NULL && i < jpeg->num_parts; i++) {
        strips[i] = room_take((size_t) jpeg->parts[i].row_length * 64 * jpeg->parts[i].high);
        problem = strips[i] == NULL ? PICTURE_NO_MEMORY : NULL;
    }
    if (problem != NULL) {
        return problem;
    }

    for (uint32_t y = 0; y < jpeg->height; y++) {
        if (y % square_height == 0) {
            for (int i = 0; i < jpeg->num_parts; i++) {
                const struct Part* part = &jpeg->parts[i];
                uint32_t first = y / square_height * part->high;

                for (uint32_t block = 0; block < part->row_length * part->high; block++) {
                    make_pixels(part->blocks[(uint64_t) first * part->row_length + block], jpeg->tables[part->table],
                        strips[i] + (uint64_t) (block / part->row_length) * 64 * part->row_length + 8 * (block % part->row_length), 8 * part->row_length);
                }
            }
        }

        // color often has fewer pixels, so those are used more than once
        const uint8_t* rows[MAX_PARTS];
        for (int i = 0; i < jpeg->num_parts; i++) {
            const struct Part* part = &jpeg->parts[i];
            rows[i] = strips[i] + (uint64_t) (y % square_height * part->high / jpeg->most_high) * 8 * part->row_length;
        }
        for (uint32_t x = 0; x < jpeg->width; x++) {
            int values[MAX_PARTS] = { 0 };

            for (int i = 0; i < jpeg->num_parts; i++) {
                values[i] = rows[i][x * jpeg->parts[i].wide / jpeg->most_wide];
            }
            *pixels++ = jpeg->num_parts == 1 ? (uint32_t) values[0] * 0x010101
                : jpeg->color_kind == 0 ? (uint32_t) (values[0] << 16 | values[1] << 8 | values[2]) : to_color(values[0], values[1], values[2]);
        }
    }
    return NULL;
}

// Cameras store pictures as they were held. Look at the same pixels in another
// order to turn them.
static void turn_picture(struct Picture* picture, int turn) {
    int64_t right = picture->width - 1;
    int64_t down = (int64_t) (picture->height - 1) * picture->step_y;
    bool is_from_right = turn == 2 || turn == 3 || turn == 7 || turn == 8;
    bool is_from_below = turn == 3 || turn == 4 || turn == 6 || turn == 7;

    picture->first += (is_from_right ? right : 0) + (is_from_below ? down : 0);
    picture->step_x = is_from_right ? -picture->step_x : picture->step_x;
    picture->step_y = is_from_below ? -picture->step_y : picture->step_y;
    if (turn >= 5) {
        int64_t step = picture->step_x;
        int side = picture->width;

        picture->step_x = picture->step_y;
        picture->step_y = step;
        picture->width = picture->height;
        picture->height = side;
    }
}

// ---- The pieces of a file ----

static const char* read_frame(struct Jpeg* jpeg, const uint8_t* piece, uint32_t length) {
    if (jpeg->num_parts != 0 || length < 6) {
        return PICTURE_DAMAGED;
    }
    jpeg->height = get16(piece + 1);
    jpeg->width = get16(piece + 3);
    int num_parts = piece[5];
    if (piece[0] != 8 || (num_parts != 1 && num_parts != 3)) {
        return "this kind of JPEG isn't supported";
    }
    if (length < 6u + 3 * num_parts || jpeg->width == 0 || jpeg->height == 0) {
        return PICTURE_DAMAGED;
    }

    jpeg->most_wide = 1;
    jpeg->most_high = 1;
    for (int i = 0; i < num_parts; i++) {
        struct Part* part = &jpeg->parts[i];

        part->id = piece[6 + 3 * i];
        part->wide = piece[7 + 3 * i] >> 4;
        part->high = piece[7 + 3 * i] & 15;
        part->table = piece[8 + 3 * i] & 3;
        if (part->wide < 1 || part->wide > 4 || part->high < 1 || part->high > 4) {
            return PICTURE_DAMAGED;
        }
        jpeg->most_wide = part->wide > jpeg->most_wide ? part->wide : jpeg->most_wide;
        jpeg->most_high = part->high > jpeg->most_high ? part->high : jpeg->most_high;
    }
    jpeg->squares_across = (jpeg->width + 8 * jpeg->most_wide - 1) / (8 * jpeg->most_wide);
    jpeg->squares_down = (jpeg->height + 8 * jpeg->most_high - 1) / (8 * jpeg->most_high);
    if (jpeg->width > PICTURE_MAX_SIDE || jpeg->height > PICTURE_MAX_SIDE || (uint64_t) jpeg->width * jpeg->height > PICTURE_MAX_PIXELS) {
        return "the picture is too big"; // before getting memory for the blocks
    }
    for (int i = 0; i < num_parts; i++) {
        struct Part* part = &jpeg->parts[i];

        part->columns = ((jpeg->width * part->wide + jpeg->most_wide - 1) / jpeg->most_wide + 7) / 8;
        part->rows = ((jpeg->height * part->high + jpeg->most_high - 1) / jpeg->most_high + 7) / 8;
        part->row_length = jpeg->squares_across * part->wide;
        size_t size = (size_t) part->row_length * jpeg->squares_down * part->high * sizeof(*part->blocks);
        part->blocks = room_take(size);
        if (part->blocks == NULL) {
            return PICTURE_NO_MEMORY;
        }
        memset(part->blocks, 0, size);
    }
    jpeg->num_parts = num_parts;
    return NULL;
}

static bool read_tables(struct Jpeg* jpeg, const uint8_t* piece, uint32_t length) {
    while (length > 0) {
        bool is_wide = piece[0] >> 4 != 0;
        uint32_t size = is_wide ? 129 : 65;

        if (length < size) {
            return false;
        }
        for (int i = 0; i < 64; i++) {
            jpeg->tables[piece[0] & 3][order[i]] = is_wide ? get16(piece + 1 + 2 * i) : piece[1 + i];
        }
        piece += size;
        length -= size;
    }
    return true;
}

static bool read_codes(struct Jpeg* jpeg, const uint8_t* piece, uint32_t length) {
    while (length > 0) {
        uint32_t count = 0;

        if (length < 17) {
            return false;
        }
        for (int i = 0; i < 16; i++) {
            count += piece[1 + i];
        }
        struct Codes* codes = piece[0] >> 4 != 0 ? &jpeg->fine_codes[piece[0] & 3] : &jpeg->smooth_codes[piece[0] & 3];
        if (count > 256 || count > length - 17 || !make_codes(codes, piece + 1, piece + 17, count)) {
            return false;
        }
        piece += 17 + count;
        length -= 17 + count;
    }
    return true;
}

// Find out how the camera was held. Numbers can be stored in two ways.
static void read_camera(struct Jpeg* jpeg, const uint8_t* piece, uint32_t length) {
    if (length < 14 || memcmp(piece, "Exif\0\0", 6) != 0) {
        return;
    }
    const uint8_t* start = piece + 6;
    uint32_t size = length - 6;
    bool is_low_first = start[0] == 'I';
    #define CAMERA16(place) (is_low_first ? start[place] | start[(place) + 1] << 8 : start[place] << 8 | start[(place) + 1])

    uint32_t list = is_low_first ? CAMERA16(4) | (uint32_t) CAMERA16(6) << 16 : (uint32_t) CAMERA16(4) << 16 | CAMERA16(6);
    if (list > size || size - list < 2) {
        return;
    }
    uint32_t count = CAMERA16(list);
    for (uint32_t i = 0; i < count && 12 * i + 14 <= size - list; i++) {
        uint32_t entry = list + 2 + 12 * i;

        if (CAMERA16(entry) == 0x112) {
            int turn = CAMERA16(entry + 8);
            jpeg->turn = turn >= 1 && turn <= 8 ? turn : 1;
        }
    }
}

const char* jpeg_read(const uint8_t* data, size_t size, struct Picture* picture) {
    static struct Jpeg jpeg;
    bool has_scan = false;

    memset(&jpeg, 0, sizeof(jpeg));
    jpeg.data = data;
    jpeg.size = size;
    jpeg.position = 2;
    jpeg.turn = 1;
    jpeg.color_kind = -1;

    while (true) {
        // the next mark: FF and what it is
        while (jpeg.position + 1 < size && (data[jpeg.position] != 0xFF || data[jpeg.position + 1] == 0 || data[jpeg.position + 1] == 0xFF)) {
            jpeg.position++;
        }
        if (size - jpeg.position < 4 || data[jpeg.position + 1] == 0xD9) {
            break; // the end
        }
        uint8_t mark = data[jpeg.position + 1];
        jpeg.position += 2;
        if ((mark >= 0xD0 && mark <= 0xD8) || mark == 0x01) {
            continue; // these have no data
        }

        const uint8_t* piece = data + jpeg.position + 2;
        uint32_t length = get16(data + jpeg.position);
        const char* problem = NULL;
        if (length < 2 || length > size - jpeg.position) {
            break;
        }
        jpeg.position += length;
        length -= 2;

        if (mark == 0xC0 || mark == 0xC1 || mark == 0xC2) {
            jpeg.is_progressive = mark == 0xC2;
            problem = read_frame(&jpeg, piece, length);
        } else if (mark == 0xC4) {
            problem = read_codes(&jpeg, piece, length) ? NULL : PICTURE_DAMAGED;
        } else if (mark >= 0xC3 && mark <= 0xCF) {
            problem = "this kind of JPEG isn't supported";
        } else if (mark == 0xDB) {
            problem = read_tables(&jpeg, piece, length) ? NULL : PICTURE_DAMAGED;
        } else if (mark == 0xDD && length >= 2) {
            jpeg.restart = get16(piece);
        } else if (mark == 0xE1) {
            read_camera(&jpeg, piece, length);
        } else if (mark == 0xEE && length >= 12 && memcmp(piece, "Adobe", 5) == 0) {
            jpeg.color_kind = piece[11];
        } else if (mark == 0xDA) {
            problem = read_scan(&jpeg, piece, length);
            has_scan = true;
        }
        if (problem != NULL) {
            return problem;
        }
    }
    if (!has_scan) {
        return PICTURE_DAMAGED;
    }

    const char* problem = make_picture(&jpeg, picture);
    if (problem == NULL) {
        turn_picture(picture, jpeg.turn);
    }
    return problem;
}
