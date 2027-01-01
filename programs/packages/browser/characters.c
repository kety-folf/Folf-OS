#include "characters.h"

// What the characters 128 to 255 of the PC's font are in Unicode (code page 437)
static const uint16_t font_characters[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF,
    0x00EE, 0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA,
    0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557,
    0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
    0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4,
    0x221E, 0x03C6, 0x03B5, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

// Letters from U+00C0 up without their accents, for those not in the font
#define FIRST_ACCENT 0xC0
static const char plain_letters[] =
    "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlL"
    "lLlNnNnNn?NnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";

struct Name {
    const char* name;
    uint32_t character;
};

// The names that pages really use. Others stay as they are.
static const struct Name names[] = {
    { "amp", 0x26 }, { "lt", 0x3C }, { "gt", 0x3E }, { "quot", 0x22 }, { "apos", 0x27 },
    { "nbsp", 0xA0 }, { "copy", 0xA9 }, { "reg", 0xAE }, { "trade", 0x2122 }, { "deg", 0xB0 },
    { "plusmn", 0xB1 }, { "middot", 0xB7 }, { "bull", 0x2022 }, { "hellip", 0x2026 }, { "mdash", 0x2014 },
    { "ndash", 0x2013 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C }, { "rdquo", 0x201D },
    { "sbquo", 0x201A }, { "bdquo", 0x201E }, { "laquo", 0xAB }, { "raquo", 0xBB }, { "lsaquo", 0x2039 },
    { "rsaquo", 0x203A }, { "euro", 0x20AC }, { "pound", 0xA3 }, { "yen", 0xA5 }, { "cent", 0xA2 },
    { "sect", 0xA7 }, { "para", 0xB6 }, { "times", 0xD7 }, { "divide", 0xF7 }, { "frac12", 0xBD },
    { "frac14", 0xBC }, { "frac34", 0xBE }, { "sup2", 0xB2 }, { "sup3", 0xB3 }, { "micro", 0xB5 },
    { "iexcl", 0xA1 }, { "iquest", 0xBF }, { "larr", 0x2190 }, { "rarr", 0x2192 }, { "uarr", 0x2191 },
    { "darr", 0x2193 }, { "harr", 0x2194 }, { "infin", 0x221E }, { "ne", 0x2260 }, { "le", 0x2264 },
    { "ge", 0x2265 }, { "asymp", 0x2248 }, { "minus", 0x2212 }, { "radic", 0x221A }, { "shy", 0xAD },
    { "zwnj", 0x200C }, { "zwj", 0x200D }, { "ensp", 0x2002 }, { "emsp", 0x2003 }, { "thinsp", 0x2009 },
    { "dagger", 0x2020 }, { "Dagger", 0x2021 }, { "permil", 0x2030 }, { "prime", 0x2032 }, { "Prime", 0x2033 },
    { "check", 0x2713 }, { "star", 0x2606 }, { "hearts", 0x2665 }, { "aacute", 0xE1 }, { "Aacute", 0xC1 },
    { "agrave", 0xE0 }, { "Agrave", 0xC0 }, { "acirc", 0xE2 }, { "Acirc", 0xC2 }, { "auml", 0xE4 },
    { "Auml", 0xC4 }, { "aring", 0xE5 }, { "Aring", 0xC5 }, { "atilde", 0xE3 }, { "Atilde", 0xC3 },
    { "aelig", 0xE6 }, { "AElig", 0xC6 }, { "ccedil", 0xE7 }, { "Ccedil", 0xC7 }, { "eacute", 0xE9 },
    { "Eacute", 0xC9 }, { "egrave", 0xE8 }, { "Egrave", 0xC8 }, { "ecirc", 0xEA }, { "Ecirc", 0xCA },
    { "euml", 0xEB }, { "Euml", 0xCB }, { "iacute", 0xED }, { "Iacute", 0xCD }, { "igrave", 0xEC },
    { "Igrave", 0xCC }, { "icirc", 0xEE }, { "Icirc", 0xCE }, { "iuml", 0xEF }, { "Iuml", 0xCF },
    { "ntilde", 0xF1 }, { "Ntilde", 0xD1 }, { "oacute", 0xF3 }, { "Oacute", 0xD3 }, { "ograve", 0xF2 },
    { "Ograve", 0xD2 }, { "ocirc", 0xF4 }, { "Ocirc", 0xD4 }, { "ouml", 0xF6 }, { "Ouml", 0xD6 },
    { "otilde", 0xF5 }, { "Otilde", 0xD5 }, { "oslash", 0xF8 }, { "Oslash", 0xD8 }, { "szlig", 0xDF },
    { "uacute", 0xFA }, { "Uacute", 0xDA }, { "ugrave", 0xF9 }, { "Ugrave", 0xD9 }, { "ucirc", 0xFB },
    { "Ucirc", 0xDB }, { "uuml", 0xFC }, { "Uuml", 0xDC }, { "yacute", 0xFD }, { "Yacute", 0xDD },
    { "yuml", 0xFF }, { "scaron", 0x161 }, { "Scaron", 0x160 }, { "oelig", 0x153 }, { "OElig", 0x152 },
    { "alpha", 0x3B1 }, { "beta", 0x3B2 }, { "gamma", 0x3B3 }, { "delta", 0x3B4 }, { "epsilon", 0x3B5 },
    { "theta", 0x3B8 }, { "lambda", 0x3BB }, { "mu", 0x3BC }, { "pi", 0x3C0 }, { "sigma", 0x3C3 },
    { "tau", 0x3C4 }, { "phi", 0x3C6 }, { "omega", 0x3C9 }, { "Omega", 0x3A9 }, { "Delta", 0x394 },
    { "Sigma", 0x3A3 },
};

static const struct Name replacements[] = {
    { "'", 0x2018 }, { "'", 0x2019 }, { ",", 0x201A }, { "'", 0x201B }, { "'", 0x2032 },
    { "\"", 0x201C }, { "\"", 0x201D }, { "\"", 0x201E }, { "\"", 0x2033 },
    { "-", 0x2010 }, { "-", 0x2011 }, { "-", 0x2012 }, { "-", 0x2013 }, { "--", 0x2014 }, { "--", 0x2015 }, { "-", 0x2212 },
    { "...", 0x2026 }, { "\xF9", 0x2022 }, { "<", 0x2039 }, { ">", 0x203A }, { "EUR", 0x20AC }, { "(c)", 0xA9 }, { "(R)", 0xAE },
    { "(tm)", 0x2122 }, { "S.", 0xA7 }, { "3/4", 0xBE }, { "^3", 0xB3 }, { "!=", 0x2260 }, { "+", 0x2020 }, { "|", 0xA6 },
    { "<-", 0x2190 }, { "^", 0x2191 }, { "->", 0x2192 }, { "v", 0x2193 }, { "<->", 0x2194 }, { "*", 0x2605 }, { "*", 0x2606 },
    { "x", 0x2713 }, { "x", 0x2714 }, { "^", 0x25B2 }, { ">", 0x25B6 }, { ">", 0x25BA }, { "v", 0x25BC }, { "o", 0x25CF }, { "o", 0x25CB },
};

#define COUNT(list) (sizeof(list) / sizeof(list[0]))

uint32_t read_utf8(const char* text, size_t length, size_t* position) {
    uint8_t first = text[*position];
    int more = first >= 0xF0 && first < 0xF5 ? 3 : first >= 0xE0 && first < 0xF0 ? 2 : first >= 0xC2 && first < 0xE0 ? 1 : 0;
    uint32_t character = more == 3 ? first & 7 : more == 2 ? first & 15 : more == 1 ? first & 31 : first;

    // what isn't right is probably from before UTF-8, and then it is the character
    for (int i = 1; i <= more; i++) {
        if (*position + i >= length || ((uint8_t) text[*position + i] & 0xC0) != 0x80) {
            (*position)++;
            return first;
        }
        character = character << 6 | ((uint8_t) text[*position + i] & 63);
    }
    *position += more + 1;
    return character;
}

static bool is_name_character(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9');
}

static int get_digit(char character, int base) {
    int value = character >= '0' && character <= '9' ? character - '0'
        : character >= 'a' && character <= 'f' ? character - 'a' + 10
        : character >= 'A' && character <= 'F' ? character - 'A' + 10 : 99;

    return value < base ? value : -1;
}

static bool read_number_entity(const char* text, size_t length, size_t* position, uint32_t* character) {
    size_t i = *position + 2;
    int base = 10;
    uint32_t value = 0;
    int digits = 0;

    if (i < length && (text[i] == 'x' || text[i] == 'X')) {
        base = 16;
        i++;
    }
    while (i < length && get_digit(text[i], base) >= 0) {
        if (value < 0x110000) {
            value = value * base + get_digit(text[i], base);
        }
        i++;
        digits++;
    }
    if (digits == 0) {
        return false;
    }
    if (i < length && text[i] == ';') {
        i++;
    }
    *position = i;
    // old pages number these like Windows does
    *character = value == 0x91 || value == 0x92 ? '\'' : value == 0x93 || value == 0x94 ? '"' : value == 0x96 || value == 0x97 ? '-'
        : value == 0x85 ? 0x2026 : value == 0x95 ? 0x2022 : value;
    return true;
}

uint32_t read_character(const char* text, size_t length, size_t* position) {
    uint32_t character;

    if (text[*position] != '&') {
        return read_utf8(text, length, position);
    }
    if (*position + 1 < length && text[*position + 1] == '#') {
        if (read_number_entity(text, length, position, &character)) {
            return character;
        }
    } else {
        size_t start = *position + 1;
        size_t end = start;

        while (end < length && end - start < 10 && is_name_character(text[end])) {
            end++;
        }
        for (size_t i = 0; i < COUNT(names); i++) {
            if (strlen(names[i].name) == end - start && memcmp(names[i].name, text + start, end - start) == 0) {
                // without the ; it may be a part of an address, like ?a=1&lt=2
                bool has_end = end < length && text[end] == ';';
                if (has_end || end == length || text[end] == ' ' || text[end] == '<') {
                    *position = end + has_end;
                    return names[i].character;
                }
            }
        }
    }
    (*position)++;
    return '&';
}

const char* to_font(uint32_t character, char one[2]) {
    one[0] = '?';
    one[1] = '\0';

    // nothing to see: joiners, directions, accents for the letter before, and such
    if (character < ' ' || character == 0x7F || character == 0xAD || (character >= 0x300 && character < 0x370)
        || (character >= 0x200B && character <= 0x200F) || (character >= 0x202A && character <= 0x202E)
        || (character >= 0x2060 && character <= 0x206F) || (character >= 0xFE00 && character <= 0xFE0F) || character == 0xFEFF) {
        return "";
    }
    if (character < 0x7F) {
        one[0] = character;
        return one;
    }
    if (character == 0xA0 || (character >= 0x2000 && character <= 0x200A) || character == 0x202F || character == 0x3000) {
        one[0] = ' ';
        return one;
    }
    for (size_t i = 0; i < COUNT(replacements); i++) {
        if (replacements[i].character == character) {
            return replacements[i].name;
        }
    }
    for (int i = 0; i < 128; i++) {
        if (font_characters[i] == character) {
            one[0] = 128 + i;
            return one;
        }
    }
    if (character >= FIRST_ACCENT && character < FIRST_ACCENT + sizeof(plain_letters) - 1) {
        one[0] = plain_letters[character - FIRST_ACCENT];
    }
    return one;
}
