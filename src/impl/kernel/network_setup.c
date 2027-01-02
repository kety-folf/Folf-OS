#include "network_setup.h"
#include "string.h"

static const struct NetSetup normal_setup = { .computer_name = "folf-os" };
static struct FatVolume* installed_volume = NULL;

// ---- Is it possible? ----

static bool is_for_a_computer(uint32_t address) {
    uint8_t first = address >> 24;

    return first != 0 && first != 127 && first < 224;
}

static bool is_for_a_computer_ip6(struct NetAddress address) {
    return !net_is_none(address) && !net_is_v4(address) && !net_is_loop(address) && !net_is_multicast(address);
}

// Ones and then zeros, with room for at least two computers.
static bool is_mask(uint32_t mask) {
    uint32_t rest = ~mask;

    return mask >= 0xFF000000 && rest >= 3 && (rest & (rest + 1)) == 0;
}

// The first and the last address of a network mean something else.
static bool is_in_network(uint32_t address, const struct NetSetup* setup) {
    uint32_t part = address & ~setup->mask;

    return (address & setup->mask) == (setup->address & setup->mask) && part != 0 && part != ~setup->mask;
}

static bool is_computer_name(const char* name) {
    size_t length = 0;

    for (; length < NET_COMPUTER_NAME_SIZE && name[length] != '\0'; length++) {
        char letter = to_lower(name[length]);
        bool is_letter = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9');

        if (!is_letter && (letter != '-' || length == 0 || name[length + 1] == '\0')) {
            return false;
        }
    }
    return length > 0 && length < NET_COMPUTER_NAME_SIZE;
}

enum SetupProblem network_setup_check(const struct NetSetup* setup) {
    if (setup->is_manual) {
        if (!is_for_a_computer(setup->address)) {
            return SETUP_BAD_ADDRESS;
        }
        if (!is_mask(setup->mask)) {
            return SETUP_BAD_MASK;
        }
        if (!is_in_network(setup->address, setup)) {
            return SETUP_BAD_ADDRESS;
        }
        if (setup->gateway != 0 && (setup->gateway == setup->address || !is_in_network(setup->gateway, setup))) {
            return SETUP_BAD_ROUTER;
        }
    }
    if (setup->ip6_mode == IP6_MANUAL) {
        struct NetAddress router = setup->ip6_router;

        if (!is_for_a_computer_ip6(setup->ip6_address) || net_is_link_local(setup->ip6_address)) {
            return SETUP_BAD_IP6_ADDRESS;
        }
        if (setup->ip6_bits < 8 || setup->ip6_bits > 128) {
            return SETUP_BAD_IP6_ADDRESS;
        }
        if (!net_is_none(router) && (!is_for_a_computer_ip6(router) || net_is_same(router, setup->ip6_address)
            || (!net_is_link_local(router) && !net_is_in_network(router, setup->ip6_address, setup->ip6_bits)))) {
            return SETUP_BAD_ROUTER;
        }
    } else if (setup->ip6_mode != IP6_AUTOMATIC && setup->ip6_mode != IP6_OFF) {
        return SETUP_BAD_IP6_ADDRESS;
    }
    for (int i = 0; i < 2; i++) {
        struct NetAddress server = setup->name_servers[i];

        if (!net_is_none(server) && !(net_is_v4(server) ? is_for_a_computer(net_v4_number(server)) : is_for_a_computer_ip6(server))) {
            return SETUP_BAD_NAME_SERVER;
        }
    }
    if (net_is_none(setup->name_servers[0]) && !net_is_none(setup->name_servers[1])) {
        return SETUP_BAD_NAME_SERVER;
    }
    return is_computer_name(setup->computer_name) ? SETUP_FINE : SETUP_BAD_COMPUTER_NAME;
}

const char* network_setup_problem(enum SetupProblem problem) {
    switch (problem) {
        case SETUP_FINE: return "OK";
        case SETUP_BAD_ADDRESS: return "this computer can't have that address";
        case SETUP_BAD_MASK: return "that is not a mask, like 255.255.255.0";
        case SETUP_BAD_ROUTER: return "the router must be in the same network";
        case SETUP_BAD_NAME_SERVER: return "that is not the address of a DNS server";
        case SETUP_BAD_IP6_ADDRESS: return "that is not an IPv6 address, like 2001:db8::5/64";
        case SETUP_BAD_COMPUTER_NAME: return "the name needs 1 to 15 letters, digits or -";
    }
    return "unknown problem";
}

// ---- The text ----

bool network_setup_read_ip6(const char* text, struct NetSetup* setup) {
    char address[NET_ADDRESS_TEXT_SIZE];
    size_t length = 0;
    uint32_t bits = 0;
    struct NetAddress found;

    if (strcmp(text, "auto") == 0 || strcmp(text, "off") == 0) {
        setup->ip6_mode = text[0] == 'a' ? IP6_AUTOMATIC : IP6_OFF;
        setup->ip6_address = setup->ip6_router = net_v4(0);
        setup->ip6_bits = 0;
        return true;
    }
    for (; text[length] != '/' && text[length] != '\0'; length++) {
        if (length + 1 == sizeof(address)) {
            return false;
        }
        address[length] = text[length];
    }
    address[length] = '\0';
    if (text[length] == '\0') {
        bits = 64; // as almost everywhere
    } else {
        for (length++; text[length] >= '0' && text[length] <= '9' && bits < 1000; length++) {
            bits = bits * 10 + (text[length] - '0');
        }
    }
    if (text[length] != '\0' || !net_read_address(address, &found) || net_is_v4(found)) {
        return false;
    }
    setup->ip6_mode = IP6_MANUAL;
    setup->ip6_address = found;
    setup->ip6_bits = bits;
    return true;
}

static void use_line(const char* name, const char* value, struct NetSetup* setup) {
    struct NetAddress any;
    uint32_t address;

    if (strcmp(name, "name") == 0 && strlen(value) < NET_COMPUTER_NAME_SIZE) {
        memset(setup->computer_name, 0, NET_COMPUTER_NAME_SIZE);
        memcpy(setup->computer_name, value, strlen(value));
    }
    if (strcmp(name, "ipv6") == 0) {
        network_setup_read_ip6(value, setup);
    }
    if (!net_read_address(value, &any)) {
        return;
    }
    if (strcmp(name, "dns") == 0) {
        setup->name_servers[!net_is_none(setup->name_servers[0])] = any;
    } else if (strcmp(name, "router6") == 0) {
        setup->ip6_router = any;
    }
    if (!net_read_v4(value, &address)) {
        return;
    }
    if (strcmp(name, "address") == 0) {
        setup->address = address;
        setup->is_manual = true;
    } else if (strcmp(name, "mask") == 0) {
        setup->mask = address;
    } else if (strcmp(name, "router") == 0) {
        setup->gateway = address;
    }
}

void network_setup_read(const char* text, size_t length, struct NetSetup* setup) {
    char words[2][48];
    size_t lengths[2] = { 0, 0 };
    int which = 0;

    *setup = normal_setup;
    setup->mask = 0xFFFFFF00;
    for (size_t i = 0; i <= length; i++) {
        char letter = i < length ? text[i] : '\n';

        if (letter == '\n') {
            words[0][lengths[0]] = '\0';
            words[1][lengths[1]] = '\0';
            use_line(words[0], words[1], setup);
            lengths[0] = lengths[1] = which = 0;
        } else if (letter == ' ') {
            which = lengths[0] > 0;
        } else if (letter != '\r' && lengths[which] + 1 < sizeof(words[0])) {
            words[which][lengths[which]++] = letter;
        }
    }
    if (!setup->is_manual) {
        setup->mask = 0;
        setup->gateway = 0;
    }
    if (setup->ip6_mode != IP6_MANUAL) {
        setup->ip6_router = net_v4(0);
    }
    if (network_setup_check(setup) != SETUP_FINE) {
        *setup = normal_setup;
    }
}

static size_t add_text(char* text, size_t length, const char* more) {
    memcpy(text + length, more, strlen(more));
    return length + strlen(more);
}

static size_t add_line(char* text, size_t length, const char* name, struct NetAddress address) {
    char address_text[NET_ADDRESS_TEXT_SIZE];

    net_write_address(address, address_text);
    length = add_text(text, length, name);
    length = add_text(text, length, address_text);
    return add_text(text, length, "\n");
}

static size_t add_bits(char* text, size_t length, uint32_t bits) {
    text[length++] = '/';
    if (bits >= 100) {
        text[length++] = '1';
    }
    if (bits >= 10) {
        text[length++] = '0' + bits / 10 % 10;
    }
    text[length++] = '0' + bits % 10;
    return length;
}

size_t network_setup_write(const struct NetSetup* setup, char text[NETWORK_SETUP_TEXT_SIZE]) {
    size_t length = add_text(text, 0, "name ");

    length = add_text(text, length, setup->computer_name);
    length = add_text(text, length, "\n");
    if (setup->is_manual) {
        length = add_line(text, length, "address ", net_v4(setup->address));
        length = add_line(text, length, "mask ", net_v4(setup->mask));
        if (setup->gateway != 0) {
            length = add_line(text, length, "router ", net_v4(setup->gateway));
        }
    }
    if (setup->ip6_mode == IP6_OFF) {
        length = add_text(text, length, "ipv6 off\n");
    } else if (setup->ip6_mode == IP6_MANUAL) {
        length = add_line(text, length, "ipv6 ", setup->ip6_address);
        length = add_bits(text, length - 1, setup->ip6_bits);
        length = add_text(text, length, "\n");
        if (!net_is_none(setup->ip6_router)) {
            length = add_line(text, length, "router6 ", setup->ip6_router);
        }
    }
    for (int i = 0; i < 2 && !net_is_none(setup->name_servers[i]); i++) {
        length = add_line(text, length, "dns ", setup->name_servers[i]);
    }
    return length;
}

// ---- The file ----

void network_setup_start(struct FatVolume* volume) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    struct NetSetup setup;
    uint32_t length;

    installed_volume = volume;
    if (fat_find(volume, NETWORK_SETUP_PATH, &entry) != FAT_OK || entry.is_folder || entry.size == 0) {
        return;
    }
    fat_open(volume, &entry, &file);
    if (fat_read(&file, data, &length) == FAT_OK) {
        network_setup_read((const char*) data, length, &setup);
        net_change_setup(&setup);
    }
}

// The file is always one sector, which disks write in one go.
static enum FatResult save(const struct NetSetup* setup) {
    char data[SECTOR_SIZE];
    struct FatEntry entry;

    memset(data, ' ', sizeof(data));
    network_setup_write(setup, data);

    enum FatResult result = fat_find(installed_volume, NETWORK_SETUP_PATH, &entry);
    if (result == FAT_OK && entry.size == SECTOR_SIZE) {
        return fat_rewrite_sector(installed_volume, &entry, (const uint8_t*) data);
    }
    if (result == FAT_OK) {
        result = fat_remove(installed_volume, &entry); // not made by us
    }
    return result == FAT_OK || result == FAT_NOT_FOUND
        ? fat_write_whole(installed_volume, NETWORK_SETUP_PATH, (const uint8_t*) data, sizeof(data)) : result;
}

enum FatResult network_setup_change(const struct NetSetup* setup) {
    enum FatResult result = installed_volume != NULL ? save(setup) : FAT_OK;

    if (result == FAT_OK) {
        net_change_setup(setup);
    }
    return result;
}
