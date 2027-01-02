#include "network.h"
#include "files.h"
#include "words.h"

// These numbers are explained in src/impl/kernel/system_calls.c.
#define CALL_DETAILS 66
#define CALL_CHANGE 67
#define CALL_CONNECT 68
#define CALL_WHO_EXACTLY 70

#define NET_PROBLEM -100 // minus one of these
static const char* const net_problems[] = {
    "", "there is no network card", "the cable is not connected", "the network gave no address",
};

// As in src/intf/network_setup.h
static const char* const setup_problems[] = {
    "", "this computer can't have that address", "that is not a mask, like 255.255.255.0", "the router must be in the same network",
    "that is not the address of a DNS server", "a name needs 1 to 15 letters, digits or -",
    "that is not an IPv6 address, like 2001:db8::5/64",
};

bool network_details(struct NetworkDetails* details) {
    memset(details, 0, sizeof(*details));
    return system_call(CALL_DETAILS, (uint64_t) details, sizeof(*details), 0) == 0;
}

const char* network_change(const struct NetworkSetup* setup) {
    int64_t result = system_call(CALL_CHANGE, (uint64_t) setup, sizeof(*setup), 0);

    if (result > 0 && result < (int64_t) (sizeof(setup_problems) / sizeof(setup_problems[0]))) {
        return setup_problems[result];
    }
    return result == 0 ? NULL : result > 0 ? "it didn't work" : problem_name(result);
}

const char* network_connect() {
    int64_t result = system_call(CALL_CONNECT, 0, 0, 0);

    if (result == 0) {
        return NULL;
    }
    if (result < NET_PROBLEM && result > NET_PROBLEM - (int64_t) (sizeof(net_problems) / sizeof(net_problems[0]))) {
        return net_problems[NET_PROBLEM - result];
    }
    return "it didn't work";
}

bool network_who(int64_t connection, struct NetworkOther* other) {
    return system_call(CALL_WHO_EXACTLY, connection, (uint64_t) other, 0) == 0;
}

void network_write_ip6(const struct NetworkSetup* setup, char text[NETWORK_IP6_TEXT_SIZE]) {
    text[0] = '\0';
    if (setup->ip6_mode == IP6_OFF) {
        add_text(text, NETWORK_IP6_TEXT_SIZE, "off");
    } else if (setup->ip6_mode == IP6_MANUAL) {
        net_write_address(setup->ip6_address, text);
        add_text(text, NETWORK_IP6_TEXT_SIZE, "/");
        add_number(text, NETWORK_IP6_TEXT_SIZE, setup->ip6_bits);
    }
}

bool network_read_ip6(const char* text, struct NetworkSetup* setup) {
    char address[NET_ADDRESS_TEXT_SIZE];
    size_t length = 0;
    uint32_t bits = 0;

    if (text[0] == '\0' || strcmp(text, "off") == 0) {
        setup->ip6_mode = text[0] == '\0' ? IP6_AUTOMATIC : IP6_OFF;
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
        bits = 64;
    } else {
        for (length++; text[length] >= '0' && text[length] <= '9' && bits < 1000; length++) {
            bits = bits * 10 + (text[length] - '0');
        }
    }
    setup->ip6_mode = IP6_MANUAL;
    setup->ip6_bits = bits;
    return text[length] == '\0' && net_read_address(address, &setup->ip6_address);
}

void network_write_address(uint32_t address, char text[NETWORK_ADDRESS_SIZE]) {
    text[0] = '\0';
    for (int i = 24; i >= 0 && address != 0; i -= 8) {
        add_number(text, NETWORK_ADDRESS_SIZE, address >> i & 0xFF);
        add_text(text, NETWORK_ADDRESS_SIZE, i > 0 ? "." : "");
    }
}

bool network_read_address(const char* text, uint32_t* address) {
    uint32_t value = 0;

    for (int i = 0; i < 4; i++) {
        uint32_t part = 0;
        int digits = 0;

        for (; *text >= '0' && *text <= '9' && digits < 4; digits++) {
            part = part * 10 + (*text++ - '0');
        }
        if (digits == 0 || part > 255 || *text != (i < 3 ? '.' : '\0')) {
            return false;
        }
        text++;
        value = value << 8 | part;
    }
    *address = value;
    return true;
}
