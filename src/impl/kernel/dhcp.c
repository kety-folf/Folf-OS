#include "dhcp.h"
#include "ip6.h"
#include "bytes.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// Getting an address takes four messages: we send "discover", a server sends
// "offer", we send "request" for that address, and the server sends "ack".

#define CLIENT_PORT 68
#define SERVER_PORT 67
#define TRIES 4
#define TRIES_WITH_IP6 2 // some networks have nothing else
#define TIMEOUT 2000

#define OPTIONS_START 240
#define MESSAGE_SIZE 300
#define MAGIC 0x63825363

#define OPTION_PAD 0
#define OPTION_MASK 1
#define OPTION_ROUTER 3
#define OPTION_NAME_SERVER 6
#define OPTION_COMPUTER_NAME 12
#define OPTION_ADDRESS 50
#define OPTION_LEASE_TIME 51
#define OPTION_TYPE 53
#define OPTION_SERVER 54
#define OPTION_WANTED 55
#define OPTION_END 255

#define DISCOVER 1
#define OFFER 2
#define REQUEST 3
#define ACK 5
#define NAK 6

struct Answer {
    uint8_t type;
    uint32_t address;
    uint32_t mask;
    uint32_t gateway;
    uint32_t name_server;
    uint32_t other_name_server;
    uint32_t server;
    uint32_t lease_seconds;
};

static uint8_t message[UDP_MAX_DATA];

static enum NetResult send_message(uint8_t type, uint32_t id, const uint8_t mac[6], const struct Answer* offer) {
    uint8_t* option = message + OPTIONS_START;

    memset(message, 0, MESSAGE_SIZE);
    message[0] = 1; // from a client
    message[1] = 1; // Ethernet
    message[2] = 6; // card address size
    set32(message + 4, id);
    set16(message + 10, 0x8000); // answer to everyone, as we have no address
    memcpy(message + 28, mac, 6);
    set32(message + 236, MAGIC);

    *option++ = OPTION_TYPE;
    *option++ = 1;
    *option++ = type;
    if (offer != NULL) {
        *option++ = OPTION_ADDRESS;
        *option++ = 4;
        set32(option, offer->address);
        option += 4;
        *option++ = OPTION_SERVER;
        *option++ = 4;
        set32(option, offer->server);
        option += 4;
    }
    uint8_t name_length = strlen(net_setup.computer_name);
    if (name_length > 0) {
        *option++ = OPTION_COMPUTER_NAME;
        *option++ = name_length;
        memcpy(option, net_setup.computer_name, name_length);
        option += name_length;
    }
    *option++ = OPTION_WANTED;
    *option++ = 3;
    *option++ = OPTION_MASK;
    *option++ = OPTION_ROUTER;
    *option++ = OPTION_NAME_SERVER;
    *option++ = OPTION_END;

    return udp_send(net_v4(IP_BROADCAST), message, MESSAGE_SIZE);
}

static bool read_answer(uint32_t length, uint32_t id, const uint8_t mac[6], struct Answer* answer) {
    if (length < OPTIONS_START || message[0] != 2 || get32(message + 4) != id || get32(message + 236) != MAGIC) {
        return false;
    }
    if (memcmp(message + 28, mac, 6) != 0) {
        return false;
    }

    memset(answer, 0, sizeof(*answer));
    answer->address = get32(message + 16);
    answer->mask = 0xFFFFFF00;
    answer->lease_seconds = 3600;

    uint32_t position = OPTIONS_START;
    while (position < length && message[position] != OPTION_END) {
        uint8_t option = message[position++];

        if (option == OPTION_PAD) {
            continue;
        }
        if (position >= length || message[position] > length - position - 1) {
            return false; // goes past the end
        }

        uint8_t size = message[position++];
        const uint8_t* data = message + position;
        position += size;

        if (option == OPTION_TYPE && size >= 1) {
            answer->type = data[0];
        } else if (size >= 4) {
            switch (option) {
                case OPTION_MASK: answer->mask = get32(data); break;
                case OPTION_ROUTER: answer->gateway = get32(data); break;
                case OPTION_NAME_SERVER:
                    answer->name_server = get32(data);
                    answer->other_name_server = size >= 8 ? get32(data + 4) : 0;
                    break;
                case OPTION_LEASE_TIME: answer->lease_seconds = get32(data); break;
                case OPTION_SERVER: answer->server = get32(data); break;
            }
        }
    }

    return true;
}

// Send a message and wait for one of two kinds of answer.
static enum NetResult ask(uint8_t type, uint32_t id, const uint8_t mac[6], const struct Answer* offer, uint8_t good, uint8_t bad, struct Answer* answer) {
    uint64_t until = timer_ms() + TIMEOUT;
    enum NetResult result = send_message(type, id, mac, offer);
    uint32_t length;

    if (result != NET_OK) {
        return result;
    }

    while ((result = udp_receive(until, message, &length)) == NET_OK) {
        if (read_answer(length, id, mac, answer) && (answer->type == good || answer->type == bad)) {
            return NET_OK;
        }
    }

    return result;
}

static bool is_usable(uint32_t address) {
    uint8_t first = address >> 24;
    return first != 0 && first != 127 && first < 224;
}

enum NetResult dhcp_get_address(const uint8_t mac[6]) {
    enum NetResult result = NET_NO_ADDRESS;

    udp_open(CLIENT_PORT, net_v4(0), SERVER_PORT);

    for (int i = 0; i < (ip6_has_address() ? TRIES_WITH_IP6 : TRIES); i++) {
        uint32_t id = net_random();
        uint64_t start = timer_ms();
        struct Answer offer;
        struct Answer answer;

        result = ask(DISCOVER, id, mac, NULL, OFFER, OFFER, &offer);
        if (result == NET_SEND_FAILED) {
            break;
        }
        if (result != NET_OK || !is_usable(offer.address)) {
            continue;
        }

        result = ask(REQUEST, id, mac, &offer, ACK, NAK, &answer);
        if (result == NET_SEND_FAILED) {
            break;
        }
        if (result != NET_OK || answer.type != ACK || !is_usable(answer.address)) {
            continue;
        }

        net_settings.address = answer.address;
        net_settings.mask = answer.mask;
        net_settings.gateway = answer.gateway;
        net_settings.name_server = answer.name_server;
        net_settings.other_name_server = answer.other_name_server;
        net_settings.renew_at = start + (uint64_t) answer.lease_seconds * 500; // half the time
        net_settings.expires_at = start + (uint64_t) answer.lease_seconds * 1000;
        udp_close();
        return NET_OK;
    }

    udp_close();
    return result == NET_SEND_FAILED ? result : NET_NO_ADDRESS;
}
