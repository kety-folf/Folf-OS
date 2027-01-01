#include "address.h"
#include "characters.h"

bool starts_with(const char* text, const char* start) {
    for (; *start != '\0'; text++, start++) {
        char character = *text >= 'A' && *text <= 'Z' ? *text + 32 : *text;

        if (character != *start) {
            return false;
        }
    }
    return true;
}

const char* find_place(const char* address) {
    for (; *address != '\0'; address++) {
        if (*address == '#') {
            return address + 1;
        }
    }
    return NULL;
}

static bool add_char(char address[ADDRESS_SIZE], size_t* length, char character) {
    if (*length + 1 >= ADDRESS_SIZE) {
        return false;
    }
    address[(*length)++] = character;
    address[*length] = '\0';
    return true;
}

// Addresses can't have spaces or special letters, so those become %20 and such.
static bool add_byte(char address[ADDRESS_SIZE], size_t* length, uint8_t byte) {
    const char* digits = "0123456789ABCDEF";

    if (byte > ' ' && byte < 0x7F && byte != '"' && byte != '<' && byte != '>') {
        return add_char(address, length, byte);
    }
    return add_char(address, length, '%') && add_char(address, length, digits[byte >> 4]) && add_char(address, length, digits[byte & 15]);
}

static bool add_utf8(char address[ADDRESS_SIZE], size_t* length, uint32_t character) {
    if (character < 0x80) {
        return add_byte(address, length, character);
    }
    if (character < 0x800) {
        return add_byte(address, length, 0xC0 | character >> 6) && add_byte(address, length, 0x80 | (character & 63));
    }
    if (character < 0x10000) {
        return add_byte(address, length, 0xE0 | character >> 12) && add_byte(address, length, 0x80 | (character >> 6 & 63))
            && add_byte(address, length, 0x80 | (character & 63));
    }
    return add_byte(address, length, 0xF0 | (character >> 18 & 7)) && add_byte(address, length, 0x80 | (character >> 12 & 63))
        && add_byte(address, length, 0x80 | (character >> 6 & 63)) && add_byte(address, length, 0x80 | (character & 63));
}

// Is there a name like "mailto:" at the start?
static bool has_scheme(const char* text) {
    for (size_t i = 0; text[i] != '\0'; i++) {
        bool is_letter = (text[i] >= 'a' && text[i] <= 'z') || (text[i] >= 'A' && text[i] <= 'Z');

        if (text[i] == ':') {
            return i > 0;
        }
        if (!is_letter && (i == 0 || ((text[i] < '0' || text[i] > '9') && text[i] != '+' && text[i] != '-' && text[i] != '.'))) {
            return false;
        }
    }
    return false;
}

static size_t find_path(const char* address) {
    size_t i = starts_with(address, "https://") ? 8 : 7;

    while (address[i] != '\0' && address[i] != '/' && address[i] != '?' && address[i] != '#') {
        i++;
    }
    return i;
}

// Remove "." and ".." from the path: /a/b/../c is /a/c.
static void remove_dots(char* address) {
    size_t start = find_path(address);
    size_t to = start;
    size_t from = start;

    while (address[from] == '/') {
        size_t end = from + 1;

        while (address[end] != '\0' && address[end] != '/' && address[end] != '?' && address[end] != '#') {
            end++;
        }
        size_t length = end - from - 1;
        bool is_last = address[end] != '/';
        bool is_dot = length == 1 && address[from + 1] == '.';
        bool is_up = length == 2 && address[from + 1] == '.' && address[from + 2] == '.';

        if (is_up) {
            while (to > start && address[--to] != '/') {
            }
        }
        if (is_dot || is_up) {
            if (is_last) {
                address[to++] = '/';
            }
        } else {
            memmove(address + to, address + from, end - from);
            to += end - from;
        }
        from = end;
    }
    memmove(address + to, address + from, strlen(address + from) + 1);
}

bool join_address(const char* base, const char* link, size_t link_length, char address[ADDRESS_SIZE]) {
    char clean[ADDRESS_SIZE];
    size_t length = 0;
    size_t position = 0;

    // without spaces around it, or line ends in it
    while (link_length > 0 && (uint8_t) link[link_length - 1] <= ' ') {
        link_length--;
    }
    while (position < link_length && (uint8_t) link[position] <= ' ') {
        position++;
    }
    clean[0] = '\0';
    while (position < link_length) {
        uint32_t character = read_character(link, link_length, &position);

        if (character != '\n' && character != '\r' && character != '\t' && !add_utf8(clean, &length, character)) {
            return false;
        }
    }

    size_t keep; // how much of the base stays
    if (starts_with(clean, "http://") || starts_with(clean, "https://")) {
        keep = 0;
    } else if (has_scheme(clean)) {
        return false;
    } else if (clean[0] == '/' && clean[1] == '/') {
        keep = starts_with(base, "https:") ? 6 : 5;
    } else if (clean[0] == '/') {
        keep = find_path(base);
    } else {
        const char* end = clean[0] == '\0' || clean[0] == '#' ? "#" : clean[0] == '?' ? "?#" : "?#";

        keep = find_path(base);
        while (base[keep] != '\0' && base[keep] != end[0] && base[keep] != end[strlen(end) - 1]) {
            keep++;
        }
        // another file in the same folder
        if (clean[0] != '\0' && clean[0] != '#' && clean[0] != '?') {
            size_t path = find_path(base);

            while (keep > path && base[keep - 1] != '/') {
                keep--;
            }
        }
    }

    bool needs_slash = keep > 0 && keep == find_path(base) && clean[0] != '/' && clean[0] != '\0' && clean[0] != '#' && clean[0] != '?';
    if (keep + needs_slash + length >= ADDRESS_SIZE) {
        return false;
    }
    memcpy(address, base, keep);
    if (needs_slash) {
        address[keep++] = '/';
    }
    memcpy(address + keep, clean, length + 1);
    remove_dots(address);
    return true;
}

bool complete_address(const char* typed, char address[ADDRESS_SIZE]) {
    size_t length = 0;

    while (*typed == ' ') {
        typed++;
    }
    if (*typed == '\0') {
        return false;
    }
    address[0] = '\0';
    if (!starts_with(typed, "http://") && !starts_with(typed, "https://")) {
        for (const char* start = "https://"; *start != '\0'; start++) {
            add_char(address, &length, *start);
        }
    }
    for (; *typed != '\0'; typed++) {
        if (!add_byte(address, &length, *typed)) {
            return false;
        }
    }
    while (length > 3 && strcmp(address + length - 3, "%20") == 0) {
        address[length -= 3] = '\0';
    }
    return true;
}
