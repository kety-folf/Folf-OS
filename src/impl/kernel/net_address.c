#include "net_address.h"
#include "bytes.h"
#include "string.h"

#include <stddef.h>

#define GROUPS 8 // of four digits

static const uint8_t v4_start[12] = { [10] = 0xFF, [11] = 0xFF };

struct NetAddress net_v4(uint32_t number) {
    struct NetAddress address = { 0 };

    if (number != 0) {
        memcpy(address.bytes, v4_start, sizeof(v4_start));
        set32(address.bytes + 12, number);
    }
    return address;
}

uint32_t net_v4_number(struct NetAddress address) {
    return net_is_v4(address) ? get32(address.bytes + 12) : 0;
}

bool net_is_v4(struct NetAddress address) {
    return memcmp(address.bytes, v4_start, sizeof(v4_start)) == 0;
}

uint8_t net_kind(struct NetAddress address) {
    return net_is_v4(address) ? NET_IP4 : NET_IP6;
}

bool net_is_same(struct NetAddress a, struct NetAddress b) {
    return memcmp(a.bytes, b.bytes, sizeof(a.bytes)) == 0;
}

bool net_is_none(struct NetAddress address) {
    return net_is_same(address, (struct NetAddress) { 0 });
}

struct NetAddress net_loop_address() {
    return (struct NetAddress) { .bytes = { [15] = 1 } };
}

bool net_is_loop(struct NetAddress address) {
    return net_v4_number(address) >> 24 == NET_THIS_COMPUTER >> 24 || net_is_same(address, net_loop_address());
}

bool net_is_link_local(struct NetAddress address) {
    return address.bytes[0] == 0xFE && (address.bytes[1] & 0xC0) == 0x80;
}

bool net_is_multicast(struct NetAddress address) {
    return address.bytes[0] == 0xFF;
}

bool net_is_in_network(struct NetAddress address, struct NetAddress network, uint32_t bits) {
    for (uint32_t i = 0; i < bits; i++) {
        if ((address.bytes[i / 8] ^ network.bytes[i / 8]) >> (7 - i % 8) & 1) {
            return false;
        }
    }
    return true;
}

// ---- Reading ----

// Reads until the end, or until something that can't be in it.
static bool read_v4(const char** text, uint32_t* number) {
    uint32_t value = 0;

    for (int i = 0; i < 4; i++) {
        uint32_t part = 0;
        int digits = 0;

        while (**text >= '0' && **text <= '9' && digits < 3) {
            part = part * 10 + (*(*text)++ - '0');
            digits++;
        }
        if (digits == 0 || part > 255 || (i < 3 && *(*text)++ != '.')) {
            return false;
        }
        value = value << 8 | part;
    }
    *number = value;
    return true;
}

bool net_read_v4(const char* text, uint32_t* number) {
    return read_v4(&text, number) && *text == '\0';
}

static int read_digit(char letter) {
    return letter >= '0' && letter <= '9' ? letter - '0' : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
        : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10 : -1;
}

static bool read_v6(const char** text, struct NetAddress* address) {
    uint8_t bytes[16] = { 0 };
    int count = 0; // of groups
    int gap = -1; // where the :: is
    const char* next = *text;

    if (next[0] == ':' && next[1] == ':') {
        gap = 0;
        next += 2;
    }
    while (count < GROUPS && read_digit(*next) >= 0) {
        const char* start = next;
        uint32_t value = 0;

        for (int digits = 0; digits < 4 && read_digit(*next) >= 0; digits++) {
            value = value << 4 | read_digit(*next++);
        }
        if (*next == '.') {
            // it can end like an IPv4 address
            if (count > GROUPS - 2 || !read_v4(&start, &value)) {
                return false;
            }
            set32(bytes + count * 2, value);
            count += 2;
            next = start;
            break;
        }
        set16(bytes + count++ * 2, value);
        if (*next != ':') {
            break;
        }
        next++;
        if (*next == ':') {
            if (gap >= 0) {
                return false;
            }
            gap = count;
            next++;
        } else if (read_digit(*next) < 0 || count == GROUPS) {
            return false; // a : at the end
        }
    }
    if (gap < 0 ? count != GROUPS : count == GROUPS) {
        return false;
    }

    memset(address, 0, sizeof(*address));
    if (gap < 0) {
        gap = count;
    }
    memcpy(address->bytes, bytes, gap * 2);
    memcpy(address->bytes + 16 - (count - gap) * 2, bytes + gap * 2, (count - gap) * 2);
    *text = next;
    return true;
}

bool net_read_address(const char* text, struct NetAddress* address) {
    bool has_bracket = *text == '[';
    struct NetAddress found;
    uint32_t number;

    if (!has_bracket && net_read_v4(text, &number)) {
        *address = net_v4(number);
        return true;
    }
    text += has_bracket;
    if (!read_v6(&text, &found) || (has_bracket && *text++ != ']') || *text != '\0') {
        return false;
    }
    *address = found;
    return true;
}

// ---- Writing ----

static char* write_v4(uint32_t number, char* text) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        uint32_t part = number >> shift & 0xFF;

        if (part >= 100) {
            *text++ = '0' + part / 100;
        }
        if (part >= 10) {
            *text++ = '0' + part / 10 % 10;
        }
        *text++ = '0' + part % 10;
        if (shift > 0) {
            *text++ = '.';
        }
    }
    return text;
}

static char* write_group(uint32_t value, char* text) {
    bool has_started = false;

    for (int shift = 12; shift >= 0; shift -= 4) {
        uint32_t digit = value >> shift & 15;

        has_started = has_started || digit != 0 || shift == 0;
        if (has_started) {
            *text++ = "0123456789abcdef"[digit];
        }
    }
    return text;
}

// The longest row of zeros becomes ::, and the first one if there are several (RFC 5952).
void net_write_address(struct NetAddress address, char text[NET_ADDRESS_TEXT_SIZE]) {
    int gap = -1;
    int gap_size = 1; // a single zero stays

    if (net_is_v4(address)) {
        *write_v4(net_v4_number(address), text) = '\0';
        return;
    }
    for (int i = 0; i < GROUPS; i++) {
        int size = 0;

        while (i + size < GROUPS && get16(address.bytes + (i + size) * 2) == 0) {
            size++;
        }
        if (size > gap_size) {
            gap = i;
            gap_size = size;
        }
    }
    for (int i = 0; i < GROUPS; i++) {
        if (i == gap) {
            *text++ = ':';
            *text++ = ':';
            i += gap_size - 1;
            continue;
        }
        if (i > 0 && i != gap + gap_size) {
            *text++ = ':';
        }
        text = write_group(get16(address.bytes + i * 2), text);
    }
    *text = '\0';
}
