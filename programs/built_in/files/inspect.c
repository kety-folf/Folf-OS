#include "inspect.h"
#include "things.h"
#include "../../lib/words.h"

#define BUFFER_SIZE (64 * 1024)
#define MOST_TEXT (16 * 1024 * 1024) // counting the lines of more takes too long

// The first part of the file, and then the next ones
static uint8_t data[BUFFER_SIZE];
static int64_t length;
static int64_t place;
static int file;

char* details_add(struct Details* details, const char* name) {
    struct Detail* detail = &details->rows[details->count < MOST_DETAILS ? details->count++ : MOST_DETAILS - 1];

    detail->name = name;
    detail->text[0] = '\0';
    return detail->text;
}

// ---- Reading ----

static bool read_more() {
    length = file_read(file, data, BUFFER_SIZE);
    place = 0;
    return length > 0;
}

static int next_byte() { // or -1
    return place < length || read_more() ? data[place++] : -1;
}

static int next_two_bytes() {
    int first = next_byte();
    int second = next_byte();

    return first < 0 || second < 0 ? -1 : first << 8 | second;
}

static bool starts_with(const char* text, size_t size) {
    return length >= (int64_t) size && memcmp(data, text, size) == 0;
}

// Numbers in the first part. Anything after it is 0.
static uint64_t get(size_t from, int size) {
    uint64_t number = 0;

    for (int i = size - 1; i >= 0; i--) {
        number = number << 8 | (from + i < (size_t) length ? data[from + i] : 0);
    }
    return number;
}

static uint32_t get_big(size_t from) {
    return get(from, 1) << 24 | get(from + 1, 1) << 16 | get(from + 2, 1) << 8 | get(from + 3, 1);
}

// ---- Pictures ----

static void add_picture(struct Details* details, uint64_t width, uint64_t height, uint64_t bits) {
    char* text = details_add(details, "Width, height");

    add_number(text, PATH_SIZE, width);
    add_text(text, PATH_SIZE, " x ");
    add_number(text, PATH_SIZE, height);
    add_text(text, PATH_SIZE, " pixels");
    if (bits > 0) {
        text = details_add(details, "Colors");
        add_number(text, PATH_SIZE, bits);
        add_text(text, PATH_SIZE, bits == 1 ? " bit for each pixel" : " bits for each pixel");
    }
}

static void add_png(struct Details* details) {
    static const uint8_t parts[] = { 1, 0, 3, 1, 2, 0, 4 }; // for each kind of color
    uint64_t kind = get(25, 1);

    add_picture(details, get_big(16), get_big(20), kind < sizeof(parts) ? get(24, 1) * parts[kind] : 0);
    if (kind == 4 || kind == 6) {
        add_text(details->rows[details->count - 1].text, PATH_SIZE, ", with see-through parts");
    }
}

static void add_bmp(struct Details* details) {
    if (get(14, 4) == 12) { // an old one
        add_picture(details, get(18, 2), get(20, 2), get(24, 2));
        return;
    }
    int32_t height = get(22, 4);

    add_picture(details, get(18, 4), height < 0 ? -(int64_t) height : height, get(28, 2));
}

// The size is somewhere after the first parts, which can be big.
static void add_jpeg(struct Details* details) {
    place = 2;
    while (true) {
        int byte = next_byte();
        int kind = next_byte();

        while (byte == 0xFF && kind == 0xFF) {
            kind = next_byte();
        }
        int size = next_two_bytes();
        if (byte != 0xFF || size < 2) {
            return; // damaged
        }
        if (kind >= 0xC0 && kind <= 0xCF && kind != 0xC4 && kind != 0xC8 && kind != 0xCC) {
            int bits = next_byte();
            int height = next_two_bytes();
            int width = next_two_bytes();
            int parts = next_byte();

            if (parts > 0) {
                add_picture(details, width, height, bits * parts);
            }
            return;
        }
        for (int i = 2; i < size; i++) {
            if (next_byte() < 0) {
                return;
            }
        }
    }
}

// ---- Programs ----

#define PART_IN_MEMORY 1
#define PART_LOADER 3
#define FOLF_START 0x8000000000 // where all programs for Folf-OS are

static void add_program(struct Details* details) {
    uint64_t parts = get(32, 8);
    uint64_t part_size = get(54, 2);
    uint64_t count = get(56, 2);
    uint64_t memory = 0;
    uint64_t first = UINT64_MAX;
    bool has_loader = false;

    for (uint64_t i = 0; i < count && parts < BUFFER_SIZE; i++, parts += part_size) {
        if (get(parts, 4) == PART_IN_MEMORY) {
            uint64_t address = get(parts + 16, 8);

            memory += get(parts + 40, 8);
            first = address < first ? address : first;
        }
        has_loader |= get(parts, 4) == PART_LOADER;
    }

    char* text = details_add(details, "Made for");
    bool is_folf = get(16, 2) == 2 && first != UINT64_MAX && first >= FOLF_START;
    if (get(4, 1) != 2 || get(18, 2) != 62) {
        add_text(text, PATH_SIZE, "another kind of computer");
        return;
    }
    add_text(text, PATH_SIZE, is_folf ? "Folf-OS" : "Linux");
    if (!is_folf) {
        add_text(details_add(details, "Libraries"), PATH_SIZE, has_loader ? "Shared, from /lib" : "In the program itself");
    }
    add_size(details_add(details, "Memory"), PATH_SIZE, memory);
    add_text(details->rows[details->count - 1].text, PATH_SIZE, " to start");
}

// ---- Text ----

static void add_script(struct Details* details) {
    char* text = details_add(details, "Runs with");
    size_t from = 2;
    size_t to = 0;

    while (from < (size_t) length && data[from] == ' ') {
        from++;
    }
    while (from < (size_t) length && data[from] >= ' ' && to < PATH_SIZE - 1) {
        text[to++] = data[from++];
    }
    text[to] = '\0';
}

static void add_text_details(struct Details* details, uint32_t size) {
    uint64_t lines = 0;
    uint64_t words = 0;
    bool is_in_word = false;
    int last = '\n';
    int byte;

    if (size > MOST_TEXT) {
        return;
    }
    place = 0;
    while ((byte = next_byte()) >= 0) {
        bool is_letter = byte > ' ';

        lines += byte == '\n';
        words += is_letter && !is_in_word;
        is_in_word = is_letter;
        last = byte;
    }
    add_long_number(details_add(details, "Lines"), PATH_SIZE, lines + (last != '\n'));
    add_long_number(details_add(details, "Words"), PATH_SIZE, words);
}

// ---- Sound ----

static void add_sound(struct Details* details) {
    uint64_t speed = get(28, 4); // bytes each second
    char* text = details_add(details, "Sound");

    if (!starts_with("RIFF", 4) || memcmp(data + 12, "fmt ", 4) != 0 || speed == 0) {
        add_text(text, PATH_SIZE, "unknown");
        return;
    }
    add_number(text, PATH_SIZE, get(24, 4));
    add_text(text, PATH_SIZE, " Hz, ");
    add_number(text, PATH_SIZE, get(34, 2));
    add_text(text, PATH_SIZE, get(22, 2) == 1 ? " bits, mono" : " bits, stereo");
}

// ---- All kinds ----

int64_t inspect(const char* path, uint32_t size, struct Details* details) {
    static const struct { const char* start; size_t size; const char* name; } others[] = {
        { "GIF8", 4, "GIF picture" },
        { "PK\3\4", 4, "ZIP, or a document that is packed like one" },
        { "\x1F\x8B", 2, "Packed file (gzip)" },
        { "\xFD" "7zXZ", 5, "Packed file (xz)" },
        { "%PDF-", 5, "PDF document" },
        { "ID3", 3, "MP3 sound" },
        { "OggS", 4, "Ogg sound" },
        { "SQLite format 3", 15, "SQLite database" },
    };
    char* kind = details_add(details, "Kind");

    file = file_open(path);
    if (file < 0) {
        add_text(kind, PATH_SIZE, "unknown, because it can't be read");
        return file;
    }
    read_more();
    if (length < 0) {
        file_close(file);
        add_text(kind, PATH_SIZE, "unknown, because it can't be read");
        return length;
    }

    if (length == 0) {
        add_text(kind, PATH_SIZE, "Empty file");
    } else if (starts_with("\x89PNG\r\n\x1A\n", 8)) {
        add_text(kind, PATH_SIZE, "PNG picture");
        add_png(details);
    } else if (starts_with("\xFF\xD8\xFF", 3)) {
        add_text(kind, PATH_SIZE, "JPEG picture");
        add_jpeg(details);
    } else if (starts_with("BM", 2) && length >= 30 && get(14, 4) >= 12 && get(14, 4) <= 124) {
        add_text(kind, PATH_SIZE, "BMP picture");
        add_bmp(details);
    } else if (starts_with("\x7F" "ELF", 4)) {
        add_text(kind, PATH_SIZE, "Program");
        add_program(details);
    } else if (starts_with("#!", 2)) {
        add_text(kind, PATH_SIZE, "Script");
        add_script(details);
        add_text_details(details, size);
    } else if (length >= 44 && starts_with("RIFF", 4) && memcmp(data + 8, "WAVE", 4) == 0) {
        add_text(kind, PATH_SIZE, "WAV sound");
        add_sound(details);
    } else {
        for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
            if (kind[0] == '\0' && starts_with(others[i].start, others[i].size)) {
                add_text(kind, PATH_SIZE, others[i].name);
            }
        }
        if (starts_with("GIF8", 4)) {
            add_picture(details, get(6, 2), get(8, 2), 0);
        } else if (kind[0] == '\0' && kind_of_start(data, length < START_SIZE ? length : START_SIZE) == KIND_TEXT) {
            add_text(kind, PATH_SIZE, "Text");
            add_text_details(details, size);
        }
        add_text(kind, PATH_SIZE, kind[0] == '\0' ? "Unknown" : "");
    }
    file_close(file);
    return 0;
}
