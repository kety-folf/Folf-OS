#include "x.h"

// Colors by name. Each pixel simply has its color, so there is nothing else to remember.

struct Name {
    const char* name;
    uint32_t color;
};

// Names with spaces or "grey" are the same as these. Most also exist with a number from 1 to
// 4, which makes them darker.
static const struct Name names[] = {
    { "aliceblue", 0xF0F8FF }, { "antiquewhite", 0xFAEBD7 }, { "aquamarine", 0x7FFFD4 }, { "azure", 0xF0FFFF }, { "beige", 0xF5F5DC },
    { "bisque", 0xFFE4C4 }, { "black", 0x000000 }, { "blanchedalmond", 0xFFEBCD }, { "blue", 0x0000FF }, { "blueviolet", 0x8A2BE2 },
    { "brown", 0xA52A2A }, { "burlywood", 0xDEB887 }, { "cadetblue", 0x5F9EA0 }, { "chartreuse", 0x7FFF00 }, { "chocolate", 0xD2691E },
    { "coral", 0xFF7F50 }, { "cornflowerblue", 0x6495ED }, { "cornsilk", 0xFFF8DC }, { "cyan", 0x00FFFF }, { "darkblue", 0x00008B },
    { "darkcyan", 0x008B8B }, { "darkgoldenrod", 0xB8860B }, { "darkgray", 0xA9A9A9 }, { "darkgreen", 0x006400 }, { "darkkhaki", 0xBDB76B },
    { "darkmagenta", 0x8B008B }, { "darkolivegreen", 0x556B2F }, { "darkorange", 0xFF8C00 }, { "darkorchid", 0x9932CC }, { "darkred", 0x8B0000 },
    { "darksalmon", 0xE9967A }, { "darkseagreen", 0x8FBC8F }, { "darkslateblue", 0x483D8B }, { "darkslategray", 0x2F4F4F },
    { "darkturquoise", 0x00CED1 }, { "darkviolet", 0x9400D3 }, { "deeppink", 0xFF1493 }, { "deepskyblue", 0x00BFFF }, { "dimgray", 0x696969 },
    { "dodgerblue", 0x1E90FF }, { "firebrick", 0xB22222 }, { "floralwhite", 0xFFFAF0 }, { "forestgreen", 0x228B22 }, { "gainsboro", 0xDCDCDC },
    { "ghostwhite", 0xF8F8FF }, { "gold", 0xFFD700 }, { "goldenrod", 0xDAA520 }, { "gray", 0xBEBEBE }, { "green", 0x00FF00 },
    { "greenyellow", 0xADFF2F }, { "honeydew", 0xF0FFF0 }, { "hotpink", 0xFF69B4 }, { "indianred", 0xCD5C5C }, { "ivory", 0xFFFFF0 },
    { "khaki", 0xF0E68C }, { "lavender", 0xE6E6FA }, { "lavenderblush", 0xFFF0F5 }, { "lawngreen", 0x7CFC00 }, { "lemonchiffon", 0xFFFACD },
    { "lightblue", 0xADD8E6 }, { "lightcoral", 0xF08080 }, { "lightcyan", 0xE0FFFF }, { "lightgoldenrod", 0xEEDD82 },
    { "lightgoldenrodyellow", 0xFAFAD2 }, { "lightgray", 0xD3D3D3 }, { "lightgreen", 0x90EE90 }, { "lightpink", 0xFFB6C1 },
    { "lightsalmon", 0xFFA07A }, { "lightseagreen", 0x20B2AA }, { "lightskyblue", 0x87CEFA }, { "lightslateblue", 0x8470FF },
    { "lightslategray", 0x778899 }, { "lightsteelblue", 0xB0C4DE }, { "lightyellow", 0xFFFFE0 }, { "limegreen", 0x32CD32 }, { "linen", 0xFAF0E6 },
    { "magenta", 0xFF00FF }, { "maroon", 0xB03060 }, { "mediumaquamarine", 0x66CDAA }, { "mediumblue", 0x0000CD }, { "mediumorchid", 0xBA55D3 },
    { "mediumpurple", 0x9370DB }, { "mediumseagreen", 0x3CB371 }, { "mediumslateblue", 0x7B68EE }, { "mediumspringgreen", 0x00FA9A },
    { "mediumturquoise", 0x48D1CC }, { "mediumvioletred", 0xC71585 }, { "midnightblue", 0x191970 }, { "mintcream", 0xF5FFFA },
    { "mistyrose", 0xFFE4E1 }, { "moccasin", 0xFFE4B5 }, { "navajowhite", 0xFFDEAD }, { "navy", 0x000080 }, { "navyblue", 0x000080 },
    { "oldlace", 0xFDF5E6 }, { "olivedrab", 0x6B8E23 }, { "orange", 0xFFA500 }, { "orangered", 0xFF4500 }, { "orchid", 0xDA70D6 },
    { "palegoldenrod", 0xEEE8AA }, { "palegreen", 0x98FB98 }, { "paleturquoise", 0xAFEEEE }, { "palevioletred", 0xDB7093 },
    { "papayawhip", 0xFFEFD5 }, { "peachpuff", 0xFFDAB9 }, { "peru", 0xCD853F }, { "pink", 0xFFC0CB }, { "plum", 0xDDA0DD },
    { "powderblue", 0xB0E0E6 }, { "purple", 0xA020F0 }, { "red", 0xFF0000 }, { "rosybrown", 0xBC8F8F }, { "royalblue", 0x4169E1 },
    { "saddlebrown", 0x8B4513 }, { "salmon", 0xFA8072 }, { "sandybrown", 0xF4A460 }, { "seagreen", 0x2E8B57 }, { "seashell", 0xFFF5EE },
    { "sienna", 0xA0522D }, { "skyblue", 0x87CEEB }, { "slateblue", 0x6A5ACD }, { "slategray", 0x708090 }, { "snow", 0xFFFAFA },
    { "springgreen", 0x00FF7F }, { "steelblue", 0x4682B4 }, { "tan", 0xD2B48C }, { "thistle", 0xD8BFD8 }, { "tomato", 0xFF6347 },
    { "turquoise", 0x40E0D0 }, { "violet", 0xEE82EE }, { "violetred", 0xD02090 }, { "wheat", 0xF5DEB3 }, { "white", 0xFFFFFF },
    { "whitesmoke", 0xF5F5F5 }, { "yellow", 0xFFFF00 }, { "yellowgreen", 0x9ACD32 },
};

#define NAME_SIZE 32

static uint32_t darken(uint32_t color, int thousandths) {
    uint32_t result = 0;

    for (int i = 0; i < 24; i += 8) {
        result |= ((color >> i & 0xFF) * thousandths + 500) / 1000 << i;
    }
    return result;
}

bool color_find(const char* name, uint32_t length, uint32_t* color) {
    static const int factors[] = { 1000, 1000, 932, 804, 545 };
    char text[NAME_SIZE];
    size_t size = 0;
    int number = -1;

    for (uint32_t i = 0; i < length; i++) {
        char letter = name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i];

        if (letter == ' ') {
            continue;
        }
        if (letter >= '0' && letter <= '9') {
            number = number < 0 ? letter - '0' : number * 10 + letter - '0';
            if (number > 100) {
                return false;
            }
            continue;
        }
        if (number >= 0 || size == sizeof(text) - 1) {
            return false;
        }
        text[size++] = letter;
    }
    text[size] = '\0';
    for (size_t i = 0; i + 4 <= size; i++) {
        if (memcmp(text + i, "grey", 4) == 0) {
            text[i + 2] = 'a';
        }
    }
    if (strcmp(text, "gray") == 0 && number >= 0) {
        *color = (number * 255 + 50) / 100 * 0x010101;
        return true;
    }
    if (number == 0 || number > 4) {
        return false;
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(names[i].name, text) == 0) {
            *color = darken(names[i].color, number < 0 ? 1000 : factors[number]);
            return true;
        }
    }
    return false;
}

static bool check_colormap(const struct Request* request, uint32_t id) {
    if (things_find(id, IS_COLORMAP) == NULL) {
        fail(request, BAD_COLORMAP, id);
        return false;
    }
    return true;
}

// Three numbers of 16 bits
static void write_color(uint8_t* data, uint32_t color) {
    set16(data, (color >> 16 & 0xFF) * 0x101);
    set16(data + 2, (color >> 8 & 0xFF) * 0x101);
    set16(data + 4, (color & 0xFF) * 0x101);
}

void request_create_colormap(const struct Request* request) {
    uint32_t id = get32(request->data + 4);

    if (clients_can_add(request, id)) {
        struct Thing* colormap = x_need(sizeof(*colormap));

        things_add(colormap, id, IS_COLORMAP, request->client);
    }
}

void request_free_colormap(const struct Request* request) {
    struct Thing* colormap = things_find(get32(request->data + 4), IS_COLORMAP);

    if (colormap == NULL) {
        fail(request, BAD_COLORMAP, get32(request->data + 4));
    } else if (colormap->client != NULL) {
        things_remove(colormap);
        x_free(colormap);
    }
}

void request_alloc_color(const struct Request* request) {
    if (check_colormap(request, get32(request->data + 4))) {
        uint32_t color = (request->data[9] << 16) | (request->data[11] << 8) | request->data[13];
        uint8_t* data = answer(request, 0, 0);

        write_color(data + 8, color);
        set32(data + 16, color);
    }
}

// These two have the name at the same place, but the answers are different.
static bool find_named(const struct Request* request, uint32_t* color) {
    uint32_t length = get16(request->data + 8);

    if (!check_colormap(request, get32(request->data + 4))) {
        return false;
    }
    if (12 + length > request->size) {
        fail(request, BAD_LENGTH, 0);
        return false;
    }
    if (!color_find((const char*) request->data + 12, length, color)) {
        fail(request, BAD_NAME, 0);
        return false;
    }
    return true;
}

void request_alloc_named(const struct Request* request) {
    uint32_t color;

    if (find_named(request, &color)) {
        uint8_t* data = answer(request, 0, 0);

        set32(data + 8, color);
        write_color(data + 12, color);
        write_color(data + 18, color);
    }
}

void request_lookup_color(const struct Request* request) {
    uint32_t color;

    if (find_named(request, &color)) {
        uint8_t* data = answer(request, 0, 0);

        write_color(data + 8, color);
        write_color(data + 14, color);
    }
}

void request_query_colors(const struct Request* request) {
    uint32_t count = (request->size - 8) / 4;

    if (check_colormap(request, get32(request->data + 4))) {
        uint8_t* data = answer(request, 0, count * 8);

        set16(data + 8, count);
        for (uint32_t i = 0; i < count; i++) {
            write_color(data + 32 + i * 8, get32(request->data + 8 + i * 4));
        }
    }
}
