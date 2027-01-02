#include "x.h"

// Text that the server draws. There is only one font, the one of Folf-OS, and programs get it
// for any name. Newer programs bring their own letters, which go through render.c.

extern const uint8_t built_in_font[256][16]; // the same as in the kernel

#define WIDTH 8
#define HEIGHT 16
#define ABOVE 12 // the line that letters stand on
#define LAST_ROW 0x26 // letters are numbered up to 0x26FF

// What numbers 128 to 255 of the font are
static const uint16_t letters[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

// Fonts of X have lines and signs at 1 to 31, for terminals.
static const uint8_t signs[32] = {
    ' ', 4, 177, '?', '?', '?', '?', 248, 241, '?', '?', 217, 191, 218, 192, 197, 196, 196, 196, 196, 196, 195, 180, 193, 194, 179, 243, 242,
    227, 216, 156, 250,
};

static const struct {
    uint16_t character;
    uint8_t letter;
} others[] = {
    { 0x2018, '\'' }, { 0x2019, '\'' }, { 0x201C, '"' }, { 0x201D, '"' }, { 0x2010, '-' }, { 0x2013, '-' }, { 0x2014, '-' }, { 0x2026, '.' },
    { 0x2022, 7 }, { 0x25CF, 7 }, { 0x25C6, 4 }, { 0x2192, 26 }, { 0x2190, 27 }, { 0x2191, 24 }, { 0x2193, 25 }, { 0x2501, 196 },
    { 0x2503, 179 }, { 0x25B2, 30 }, { 0x25BC, 31 }, { 0x25B6, 16 }, { 0x25C0, 17 }, { 0x00D7, 'x' }, { 0x00AD, '-' },
};

uint8_t font_letter(uint32_t character) {
    if (character < 32) {
        return signs[character];
    }
    if (character < 127) {
        return character;
    }
    for (int i = 0; i < 128; i++) {
        if (letters[i] == character) {
            return 128 + i;
        }
    }
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        if (others[i].character == character) {
            return others[i].letter;
        }
    }
    return '?';
}

// The font "symbol" has Greek letters and mathematics at the places of normal ones.
static const uint8_t symbols[][2] = {
    { 'a', 224 }, { 'b', 225 }, { 'G', 226 }, { 'p', 227 }, { 'S', 228 }, { 's', 229 }, { 'm', 230 }, { 't', 231 }, { 'F', 232 }, { 'Q', 233 },
    { 'W', 234 }, { 'd', 235 }, { 'f', 237 }, { 'e', 238 }, { 'D', 127 }, { '`', ' ' }, { 0xA3, 243 }, { 0xA5, 236 }, { 0xB0, 248 }, { 0xB1, 241 },
    { 0xB3, 242 }, { 0xB8, 246 }, { 0xBA, 240 }, { 0xBB, 247 }, { 0xC7, 239 }, { 0xD6, 251 }, { 0xAC, 27 }, { 0xAD, 24 }, { 0xAE, 26 }, { 0xAF, 25 },
};

static uint8_t find_letter(const struct Font* font, uint32_t character) {
    for (size_t i = 0; i < sizeof(symbols) / sizeof(symbols[0]) && font->has_symbols; i++) {
        if (symbols[i][0] == character) {
            return symbols[i][1];
        }
    }
    return font_letter(character);
}

// ---- Names ----

static char small(char letter) {
    return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
}

// Does a name fit a pattern with * and ? in it?
static bool fits(const char* pattern, uint32_t length, const char* name) {
    while (length > 0) {
        if (*pattern == '*') {
            while (length > 0 && *pattern == '*') {
                pattern++;
                length--;
            }
            for (; *name != '\0'; name++) {
                if (fits(pattern, length, name)) {
                    return true;
                }
            }
            return length == 0;
        }
        if (*name == '\0' || (*pattern != '?' && small(*pattern) != small(*name))) {
            return false;
        }
        pattern++;
        name++;
        length--;
    }
    return *name == '\0';
}

static const char* const short_names[] = { "fixed", "cursor", "8x16", "6x13", "7x14", "8x13", "9x15", "10x20", "vga", "variable" };
#define NUM_SHORT 10
static const char* const families[] = { "misc-fixed", "adobe-courier", "adobe-helvetica", "adobe-times" };
static const char* const alphabets[] = { "iso8859-1", "iso10646-1" };
#define NUM_NAMES (NUM_SHORT + 4 * 2 * 2 * 2)
#define NAME_SIZE 100

static void add(char* name, const char* text) {
    memcpy(name + strlen(name), text, strlen(text) + 1);
}

static void make_name(int number, char name[NAME_SIZE]) {
    name[0] = '\0';
    if (number < NUM_SHORT) {
        add(name, short_names[number]);
        return;
    }
    number -= NUM_SHORT;
    add(name, "-");
    add(name, families[number / 8]);
    add(name, number & 4 ? "-bold" : "-medium");
    add(name, number & 2 ? "-r-normal--32-240-100-100-c-160-" : "-r-normal--16-120-100-100-c-80-");
    add(name, alphabets[number & 1]);
}

static struct Font normal = { .users = 1, .scale = 1 };

struct Font* font_normal() {
    return &normal;
}

// Look at a name with dashes, like the ones above. False if it is for another alphabet.
static bool read_name(const char* name, uint32_t length, struct Font* font) {
    uint32_t starts[16];
    int count = 0;

    for (uint32_t i = 0; i < length && count < 16; i++) {
        if (name[i] == '-') {
            starts[count++] = i + 1;
        }
    }
    if (count >= 14) {
        int size = 0;

        for (uint32_t i = starts[6]; i < length && name[i] >= '0' && name[i] <= '9' && size < 1000; i++) {
            size = size * 10 + name[i] - '0';
        }
        font->scale = size >= 24 ? (size + 8) / 16 : 1;
        font->is_bold = small(name[starts[2]]) == 'b';
        font->has_symbols = small(name[starts[1]]) == 's' && small(name[starts[1] + 1]) == 'y';

        const char* alphabet = name + starts[12];
        uint32_t left = length - starts[12];
        return alphabet[0] == '*' || (left >= 7 && (fits(alphabet, left, "iso8859-1") || fits(alphabet, left, "iso8859-15") || fits(alphabet, left, "iso10646-1")));
    }
    for (uint32_t i = 0; i + 4 <= length; i++) {
        font->is_bold |= memcmp(name + i, "bold", 4) == 0;
    }
    return true;
}

static bool is_cursor_name(const char* name, uint32_t length) {
    return length == 6 && fits(name, length, "cursor");
}

// ---- Fonts ----

struct Font* font_find(const struct Request* request, uint32_t id) {
    struct Font* font = (struct Font*) things_find(id, IS_FONT);

    if (font == NULL) {
        fail(request, BAD_FONT, id);
    }
    return font;
}

void font_release(struct Font* font) {
    if (font != NULL && --font->users == 0) {
        x_free(font);
    }
}

void request_open_font(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    uint32_t length = get16(request->data + 8);
    const char* name = (const char*) request->data + 12;
    struct Font found = { .users = 1, .scale = 1 };
    bool is_known = false;

    if (12 + length > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    if (!clients_can_add(request, id)) {
        return;
    }
    for (int i = 0; i < NUM_NAMES && !is_known; i++) {
        char other[NAME_SIZE];

        make_name(i, other);
        if (fits(name, length, other)) {
            is_known = true;
            read_name(other, strlen(other), &found);
        }
    }
    if (length > 0 && name[0] == '-') {
        is_known = read_name(name, length, &found);
    }
    if (!is_known) {
        fail(request, BAD_NAME, 0);
        return;
    }
    found.is_for_cursors = is_cursor_name(name, length);
    struct Font* font = x_need(sizeof(*font));
    *font = found;
    things_add(&font->thing, id, IS_FONT, request->client);
}

void request_close_font(const struct Request* request) {
    struct Font* font = font_find(request, get32(request->data + 4));

    if (font != NULL) {
        things_remove(&font->thing);
        font_release(font);
    }
}

// What is drawn with a font can also be asked with a GC.
static const struct Font* find_font_or_gc(const struct Request* request, uint32_t id) {
    const struct GC* gc = (struct GC*) things_find(id, IS_GC);

    return gc != NULL ? gc->font : font_find(request, id);
}

static void write_size(uint8_t* data, int scale) {
    set16(data, 0);
    set16(data + 2, WIDTH * scale);
    set16(data + 4, WIDTH * scale);
    set16(data + 6, ABOVE * scale);
    set16(data + 8, (HEIGHT - ABOVE) * scale);
}

#define NUM_PROPERTIES 7

// The part that the two answers with everything about a font share
static uint8_t* describe(const struct Request* request, const struct Font* font, const char* name, uint32_t length) {
    bool is_listed = name != NULL;
    int number = NUM_SHORT + (font->is_bold ? 4 : 0) + (font->scale > 1 ? 2 : 0) + 1;
    char own_name[NAME_SIZE];
    uint8_t* data = answer(request, is_listed ? length : 0, 28 + NUM_PROPERTIES * 8 + length);

    make_name(number, own_name);
    write_size(data + 8, font->scale);
    write_size(data + 24, font->scale);
    set16(data + 42, 255); // the last one in each row
    set16(data + 44, '?');
    set16(data + 46, NUM_PROPERTIES);
    data[50] = LAST_ROW;
    data[51] = 1; // all letters exist
    set16(data + 52, ABOVE * font->scale);
    set16(data + 54, (HEIGHT - ABOVE) * font->scale);

    const uint32_t properties[NUM_PROPERTIES][2] = {
        { atom_named("FONT"), atom_named(own_name) },
        { atom_named("PIXEL_SIZE"), HEIGHT * font->scale },
        { atom_named("POINT_SIZE"), 120 * font->scale },
        { atom_named("AVERAGE_WIDTH"), WIDTH * 10 * font->scale },
        { atom_named("SPACING"), atom_named("C") },
        { atom_named("CHARSET_REGISTRY"), atom_named("ISO10646") },
        { atom_named("CHARSET_ENCODING"), atom_named("1") },
    };
    for (int i = 0; i < NUM_PROPERTIES; i++) {
        set32(data + 60 + i * 8, properties[i][0]);
        set32(data + 64 + i * 8, properties[i][1]);
    }
    if (is_listed) {
        memcpy(data + 60 + NUM_PROPERTIES * 8, name, length);
    }
    return data;
}

void request_query_font(const struct Request* request) {
    const struct Font* font = find_font_or_gc(request, get32(request->data + 4));

    if (font != NULL) {
        describe(request, font, NULL, 0);
    }
}

void request_text_size(const struct Request* request) {
    const struct Font* font = find_font_or_gc(request, get32(request->data + 4));
    int count = (request->size - 8) / 2 - (request->detail != 0 ? 1 : 0);

    if (font != NULL) {
        uint8_t* data = answer(request, 0, 0);

        count = count < 0 ? 0 : count;
        set16(data + 8, ABOVE * font->scale);
        set16(data + 10, (HEIGHT - ABOVE) * font->scale);
        set16(data + 12, ABOVE * font->scale);
        set16(data + 14, (HEIGHT - ABOVE) * font->scale);
        set32(data + 16, count * WIDTH * font->scale);
        set32(data + 24, count * WIDTH * font->scale);
    }
}

void request_list_fonts(const struct Request* request) {
    int most = get16(request->data + 4);
    uint32_t length = get16(request->data + 6);
    const char* pattern = (const char*) request->data + 8;
    bool has_details = request->code == 50;
    int found[NUM_NAMES];
    int count = 0;
    uint32_t total = 0;
    char name[NAME_SIZE];

    if (8 + length > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    for (int i = 0; i < NUM_NAMES && count < most; i++) {
        make_name(i, name);
        if (fits(pattern, length, name)) {
            found[count++] = i;
            total += 1 + strlen(name);
        }
    }
    if (!has_details) {
        uint8_t* data = answer(request, 0, total);

        set16(data + 8, count);
        data += 32;
        for (int i = 0; i < count; i++) {
            make_name(found[i], name);
            *data++ = strlen(name);
            memcpy(data, name, strlen(name));
            data += strlen(name);
        }
        return;
    }
    for (int i = 0; i < count; i++) {
        struct Font font = { .scale = 1 };

        make_name(found[i], name);
        read_name(name, strlen(name), &font);
        set32(describe(request, &font, name, strlen(name)) + 56, count - 1 - i);
    }
    answer(request, 0, 28); // without a name, this is the end
}

// ---- Drawing ----

static void draw_letter(const struct Target* target, const struct GC* gc, int x, int y, uint32_t character) {
    const uint8_t* rows = built_in_font[find_letter(gc->font, character)];
    int scale = gc->font->scale;
    struct Box all = { x, y - ABOVE * scale, x + WIDTH * scale, y + (HEIGHT - ABOVE) * scale };
    struct Box around = { 0 };
    bool is_simple = gc->fill_style == 0 && gc->function == 3 && scale == 1;

    for (int i = 0; i < target->region.count; i++) {
        struct Box box = box_cut(all, target->region.boxes[i]);

        if (box_is_empty(box)) {
            continue;
        }
        around = box_join(around, box);
        for (int row = box.top; row < box.bottom && is_simple; row++) {
            uint32_t* to = target->picture->pixels + (size_t) row * target->picture->width;
            uint8_t bits = rows[row - all.top];

            bits |= gc->font->is_bold ? bits >> 1 : 0;
            for (int column = box.left; column < box.right; column++) {
                if (bits & 0x80 >> (column - all.left)) {
                    draw_pixel(gc, &to[column], gc->color);
                }
            }
        }
    }
    if (is_simple) {
        target_damage(target, around);
        return;
    }
    for (int row = 0; row < HEIGHT; row++) {
        uint8_t bits = rows[row] | (gc->font->is_bold ? rows[row] >> 1 : 0);

        for (int column = 0; column < WIDTH; column++) {
            int start = column;

            while (column < WIDTH && bits & 0x80 >> column) {
                column++;
            }
            if (column > start) {
                draw_box(target, gc, (struct Box) { x + start * scale, all.top + row * scale, x + column * scale, all.top + (row + 1) * scale });
            }
        }
    }
}

static uint32_t read_letter(const uint8_t* data, int number, bool is_wide) {
    return is_wide ? data[number * 2] << 8 | data[number * 2 + 1] : data[number];
}

void request_poly_text(const struct Request* request) {
    bool is_wide = request->code == 75;
    const uint8_t* data = request->data + 16;
    const uint8_t* end = request->data + request->size;
    struct Target target;
    struct GC* gc;

    if (!drawing_start(request, &target, &gc)) {
        return;
    }
    int x = target.x + (int16_t) get16(request->data + 12);
    int y = target.y + (int16_t) get16(request->data + 14);
    while (data + 2 <= end) {
        int count = data[0];

        if (count == 255) {
            // another font from here on
            if (data + 5 > end) {
                break;
            }
            struct Font* font = font_find(request, (uint32_t) data[1] << 24 | data[2] << 16 | data[3] << 8 | data[4]);
            if (font == NULL) {
                break;
            }
            font->users++;
            font_release(gc->font);
            gc->font = font;
            data += 5;
            continue;
        }
        int size = count * (is_wide ? 2 : 1);
        if (data + 2 + size > end) {
            break;
        }
        x += (int8_t) data[1];
        data += 2;
        for (int i = 0; i < count; i++) {
            draw_letter(&target, gc, x, y, read_letter(data, i, is_wide));
            x += WIDTH * gc->font->scale;
        }
        data += size;
    }
    target_free(&target);
}

void request_image_text(const struct Request* request) {
    bool is_wide = request->code == 77;
    int count = request->detail;
    struct Target target;
    struct GC* gc;

    if (16 + (uint32_t) count * (is_wide ? 2 : 1) > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    if (!drawing_start(request, &target, &gc)) {
        return;
    }
    int scale = gc->font->scale;
    int x = target.x + (int16_t) get16(request->data + 12);
    int y = target.y + (int16_t) get16(request->data + 14);
    struct GC plain = *gc;
    plain.function = 3;
    plain.fill_style = 0;
    plain.color = gc->background;
    draw_box(&target, &plain, (struct Box) { x, y - ABOVE * scale, x + count * WIDTH * scale, y + (HEIGHT - ABOVE) * scale });
    plain.color = gc->color;
    for (int i = 0; i < count; i++) {
        draw_letter(&target, &plain, x + i * WIDTH * scale, y, read_letter(request->data + 16, i, is_wide));
    }
    target_free(&target);
}
