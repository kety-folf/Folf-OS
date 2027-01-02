#include "firewall_text.h"
#include "string.h"

#define V4_BITS 96 // of an IPv4 address that are always the same
#define WORD_SIZE (NET_ADDRESS_TEXT_SIZE + 4)
#define LAST_PORT 65535

// ---- Reading ----

// False at the end, or if the word is too long.
static bool next_word(const char** text, char word[WORD_SIZE]) {
    size_t length = 0;

    while (**text == ' ') {
        ++*text;
    }
    for (; **text != ' ' && **text != '\0'; ++*text) {
        if (length + 1 == WORD_SIZE) {
            return false;
        }
        word[length++] = **text;
    }
    word[length] = '\0';
    return length > 0;
}

static bool read_number(const char** text, uint32_t most, uint32_t* number) {
    const char* start = *text;

    *number = 0;
    for (; **text >= '0' && **text <= '9' && *number <= most; ++*text) {
        *number = *number * 10 + (**text - '0');
    }
    return *text != start && *number <= most;
}

static bool read_ports(const char* text, struct FirewallRule* rule) {
    uint32_t first;
    uint32_t last;

    if (!read_number(&text, LAST_PORT, &first)) {
        return false;
    }
    last = first;
    if (*text == '-') {
        text++;
        if (!read_number(&text, LAST_PORT, &last)) {
            return false;
        }
    }
    rule->first_port = first;
    rule->last_port = last;
    return *text == '\0';
}

static bool read_network(const char* text, struct FirewallRule* rule) {
    char address[WORD_SIZE];
    size_t length = 0;

    for (; text[length] != '/' && text[length] != '\0'; length++) {
        address[length] = text[length];
    }
    address[length] = '\0';
    if (!net_read_address(address, &rule->address)) {
        return false;
    }

    uint32_t start = net_is_v4(rule->address) ? V4_BITS : 0;
    uint32_t bits = 128 - start;
    if (text[length] == '/') {
        text += length + 1;
        if (!read_number(&text, 128 - start, &bits) || *text != '\0' || bits == 0) {
            return false;
        }
    }
    rule->bits = start + bits;
    // the rest doesn't matter, and would only look wrong
    for (uint32_t i = rule->bits; i < 128; i++) {
        rule->address.bytes[i / 8] &= ~(0x80 >> i % 8);
    }
    return true;
}

bool firewall_read_rule(const char* text, struct FirewallRule* rule) {
    char word[WORD_SIZE];
    bool has_ports = false;
    bool has_address = false;

    memset(rule, 0, sizeof(*rule));
    rule->protocols = FIREWALL_BOTH;
    rule->first_port = 1;
    rule->last_port = LAST_PORT;
    if (!next_word(&text, word)) {
        return false;
    }
    rule->kind = strcmp(word, "allow") == 0 ? FIREWALL_ALLOW : strcmp(word, "block") == 0 ? FIREWALL_BLOCK : 0;

    bool is_more = next_word(&text, word);
    if (is_more && (strcmp(word, "tcp") == 0 || strcmp(word, "udp") == 0)) {
        rule->protocols = word[0] == 't' ? FIREWALL_TCP : FIREWALL_UDP;
        has_ports = true; // or all of them
        is_more = next_word(&text, word);
    }
    if (is_more && read_ports(word, rule)) {
        has_ports = true;
        is_more = next_word(&text, word);
    }
    if (is_more && strcmp(word, rule->kind == FIREWALL_ALLOW ? "from" : "to") == 0) {
        has_address = next_word(&text, word) && read_network(word, rule);
        is_more = !has_address || next_word(&text, word);
    }
    return !is_more && *text == '\0' && (has_ports || has_address) && firewall_is_good_rule(rule);
}

// ---- Writing ----

static size_t add(char* text, size_t length, const char* more) {
    memcpy(text + length, more, strlen(more) + 1);
    return length + strlen(more);
}

static size_t add_number(char* text, size_t length, uint32_t number) {
    char digits[11];
    int place = sizeof(digits) - 1;

    digits[place] = '\0';
    do {
        digits[--place] = '0' + number % 10;
        number /= 10;
    } while (number > 0);
    return add(text, length, digits + place);
}

void firewall_write_rule(const struct FirewallRule* rule, char text[FIREWALL_TEXT_SIZE]) {
    bool is_allow = rule->kind == FIREWALL_ALLOW;
    size_t length = add(text, 0, is_allow ? "allow" : "block");

    if (rule->protocols != FIREWALL_BOTH) {
        length = add(text, length, rule->protocols == FIREWALL_TCP ? " tcp" : " udp");
    }
    if (rule->first_port > 1 || rule->last_port < LAST_PORT || (rule->protocols == FIREWALL_BOTH && rule->bits == 0)) {
        length = add_number(text, add(text, length, " "), rule->first_port);
        if (rule->last_port != rule->first_port) {
            length = add_number(text, add(text, length, "-"), rule->last_port);
        }
    }
    if (rule->bits > 0) {
        char address[NET_ADDRESS_TEXT_SIZE];

        net_write_address(rule->address, address);
        length = add(text, add(text, length, is_allow ? " from " : " to "), address);
        if (rule->bits < 128) {
            add_number(text, add(text, length, "/"), rule->bits - (net_is_v4(rule->address) ? V4_BITS : 0));
        }
    }
}

// ---- Checking ----

bool firewall_is_good_rule(const struct FirewallRule* rule) {
    if ((rule->kind != FIREWALL_ALLOW && rule->kind != FIREWALL_BLOCK) || rule->protocols == 0 || rule->protocols > FIREWALL_BOTH
        || rule->first_port == 0 || rule->first_port > rule->last_port || rule->bits > 128) {
        return false;
    }
    if (rule->bits == 0) {
        return net_is_none(rule->address);
    }
    // 0.0.0.0 would read as no address
    return !net_is_none(rule->address) && (!net_is_v4(rule->address) || (rule->bits > V4_BITS && net_v4_number(rule->address) != 0));
}

bool firewall_is_same_rule(const struct FirewallRule* a, const struct FirewallRule* b) {
    return a->kind == b->kind && a->protocols == b->protocols && a->first_port == b->first_port && a->last_port == b->last_port
        && a->bits == b->bits && net_is_same(a->address, b->address);
}
