#include "dns.h"
#include "bytes.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

#define DNS_PORT 53
#define TRIES 4 // in turns, if there are more servers
#define TIMEOUT 2000

#define HEADER_SIZE 12
#define MAX_NAME_SIZE 255
#define TYPE_ADDRESS 1
#define TYPE_ADDRESS_IP6 28
#define CLASS_INTERNET 1
#define FLAG_ANSWER 0x8000
#define FLAG_ASK_OTHERS 0x0100
#define ERROR_NAME_NOT_FOUND 3

static uint8_t answer[UDP_MAX_DATA];

// "github.com" -> 6 "github" 3 "com" 0. Returns the size, or 0 if invalid.
static uint32_t write_name(const char* name, uint8_t data[MAX_NAME_SIZE]) {
    uint32_t size = 0;

    while (*name != '\0') {
        uint32_t length = 0;

        while (name[length] != '\0' && name[length] != '.') {
            char character = to_lower(name[length]);
            bool is_allowed = (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9')
                || character == '-' || character == '_';

            if (!is_allowed) {
                return 0;
            }
            length++;
        }
        if (length == 0 || length > 63 || size + 1 + length + 1 > MAX_NAME_SIZE) {
            return 0;
        }

        data[size++] = length;
        memcpy(data + size, name, length);
        size += length;
        name += length;
        if (*name == '.') {
            name++;
        }
    }

    if (size > 0) {
        data[size++] = 0;
    }
    return size;
}

// Move past a name in the answer. A name ends with a 0, or with a link to
// another name, which we don't need to follow.
static bool skip_name(uint32_t length, uint32_t* position) {
    while (*position < length) {
        uint8_t size = answer[*position];

        if (size == 0) {
            *position += 1;
            return true;
        }
        if ((size & 0xC0) == 0xC0) {
            *position += 2;
            return *position <= length;
        }
        if (size & 0xC0) {
            return false;
        }
        *position += 1 + size;
    }

    return false;
}

// Does this answer our question? The name may differ in upper or lower case.
static bool is_answer_to(const uint8_t* question, uint32_t question_size, uint32_t length) {
    if (length < question_size || get16(answer) != get16(question) || !(get16(answer + 2) & FLAG_ANSWER) || get16(answer + 4) != 1) {
        return false;
    }

    for (uint32_t i = HEADER_SIZE; i < question_size; i++) {
        if (to_lower(answer[i]) != to_lower(question[i])) {
            return false;
        }
    }

    return true;
}

static enum NetResult read_answer(uint32_t question_size, uint32_t length, bool is_ip6, struct NetAddress* address) {
    uint32_t position = question_size;
    uint16_t error = get16(answer + 2) & 0x000F;
    uint16_t count = get16(answer + 6);

    if (error == ERROR_NAME_NOT_FOUND) {
        return NET_NAME_NOT_FOUND;
    }
    if (error != 0) {
        return NET_TIMEOUT; // the server has a problem, so try again
    }

    // Skip other kinds of answer, such as "this is another name for...". The
    // server follows those for us and adds the final address.
    for (uint16_t i = 0; i < count; i++) {
        if (!skip_name(length, &position) || length - position < 10) {
            return NET_NAME_NOT_FOUND;
        }

        uint16_t type = get16(answer + position);
        uint16_t class = get16(answer + position + 2);
        uint16_t size = get16(answer + position + 8);
        position += 10;
        if (size > length - position) {
            return NET_NAME_NOT_FOUND;
        }

        if (!is_ip6 && type == TYPE_ADDRESS && class == CLASS_INTERNET && size == 4) {
            *address = net_v4(get32(answer + position));
            return NET_OK;
        }
        if (is_ip6 && type == TYPE_ADDRESS_IP6 && class == CLASS_INTERNET && size == 16) {
            memcpy(address->bytes, answer + position, size);
            return net_is_v4(*address) || net_is_none(*address) ? NET_NAME_NOT_FOUND : NET_OK;
        }
        position += size;
    }

    return NET_NAME_NOT_FOUND;
}

enum NetResult dns_find(const char* name, bool is_ip6, struct NetAddress* address) {
    uint8_t question[HEADER_SIZE + MAX_NAME_SIZE + 4] = { 0 };
    uint32_t name_size = write_name(name, question + HEADER_SIZE);
    uint32_t question_size = HEADER_SIZE + name_size + 4;
    enum NetResult result = NET_TIMEOUT;
    struct NetAddress servers[NET_MOST_NAME_SERVERS];
    int count = net_name_servers(servers);
    // some old servers never answer questions about IPv6
    int tries = is_ip6 && net_settings.address != 0 ? count : TRIES;

    if (name_size == 0) {
        return NET_BAD_NAME;
    }
    if (count == 0) {
        return NET_NO_NAME_SERVER;
    }

    set16(question + 2, FLAG_ASK_OTHERS);
    set16(question + 4, 1); // one question
    set16(question + HEADER_SIZE + name_size, is_ip6 ? TYPE_ADDRESS_IP6 : TYPE_ADDRESS);
    set16(question + HEADER_SIZE + name_size + 2, CLASS_INTERNET);

    for (int i = 0; i < tries && (result == NET_TIMEOUT || (result == NET_UNREACHABLE && count > 1)); i++) {
        uint64_t until = timer_ms() + TIMEOUT;
        uint32_t length;
        struct NetAddress server = servers[i % count];

        // A random port and number make it hard to send us a fake answer.
        udp_open(49152 + net_random() % 16384, server, DNS_PORT);
        set16(question, net_random());

        result = udp_send(server, question, question_size);
        while (result == NET_OK) {
            result = udp_receive(until, answer, &length);
            if (result == NET_OK && is_answer_to(question, question_size, length)) {
                result = read_answer(question_size, length, is_ip6, address);
                break;
            }
        }
    }

    udp_close();
    return result;
}
