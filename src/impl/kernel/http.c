#include "http.h"
#include "net.h"
#include "string.h"
#include "tcp.h"
#include "timer.h"
#include "tls.h"

#include <stddef.h>

#define LINE_SIZE 2048
#define MAX_HEADER_LINES 200
#define MAX_FORWARDS 5
#define SILENCE_TIMEOUT 15000
#define BAD_ANSWER "the server gave an answer that makes no sense"

static const struct HttpHandlers* handlers;
static bool is_secure; // the connection that is open now

// What has arrived but isn't used yet
static uint8_t received[4096];
static uint32_t position;
static uint32_t available;
static bool is_ended;

// What the server says about the file
struct Answer {
    int status;
    bool has_length;
    uint64_t length;
    bool is_chunked;
    char forward[LINE_SIZE]; // where to look instead, or empty
    char type[100];
};

static struct HttpUrl last_url; // changes when the server forwards us
static struct Answer last_answer;

// ---- Addresses ----

static bool starts_with(const char* text, const char* start) {
    while (*start != '\0') {
        if (to_lower(*text++) != *start++) {
            return false;
        }
    }

    return true;
}

static bool is_digit(char character) {
    return character >= '0' && character <= '9';
}

static bool is_host_character(char character) {
    char lower = to_lower(character);

    return (lower >= 'a' && lower <= 'z') || is_digit(character) || character == '.' || character == '-';
}

const char* http_read_url(const char* text, struct HttpUrl* url) {
    size_t length = 0;

    url->host[0] = '\0';
    url->is_secure = starts_with(text, "https://");
    if (url->is_secure) {
        text += 8;
    } else if (starts_with(text, "http://")) {
        text += 7;
    }

    if (*text == '[') {
        // like [2001:db8::1]
        struct NetAddress address;

        do {
            if (length == NET_ADDRESS_TEXT_SIZE || *text == '\0') {
                return "not a web address";
            }
            url->host[length++] = *text;
        } while (*text++ != ']');
        url->host[length] = '\0';
        if (!net_read_address(url->host, &address)) {
            return "not a web address";
        }
    }
    while (url->host[0] != '[' && is_host_character(*text)) {
        if (length == HTTP_HOST_SIZE - 1) {
            return "the address is too long";
        }
        url->host[length++] = *text++;
    }
    url->host[length] = '\0';
    if (length == 0) {
        return "not a web address";
    }

    url->port = url->is_secure ? 443 : 80;
    if (*text == ':') {
        uint32_t port = 0;

        text++;
        while (is_digit(*text) && port <= UINT16_MAX) {
            port = port * 10 + (*text++ - '0');
        }
        if (port == 0 || port > UINT16_MAX) {
            return "not a web address";
        }
        url->port = port;
    }
    if (*text != '\0' && *text != '/' && *text != '?' && *text != '#') {
        return "not a web address";
    }

    length = 0;
    if (*text != '/') {
        url->path[length++] = '/';
    }
    // the part after # is only for web browsers
    for (; *text != '\0' && *text != '#'; text++) {
        // anything else could change the meaning of our request
        if (*text <= ' ' || *text > '~') {
            return "the address has a character that isn't allowed";
        }
        if (length == HTTP_PATH_SIZE - 1) {
            return "the address is too long";
        }
        url->path[length++] = *text;
    }
    url->path[length] = '\0';

    return NULL;
}

// ---- Connecting ----

static void close() {
    if (is_secure) {
        tls_close();
    } else {
        tcp_close();
    }
}

static enum NetResult connect(const struct HttpUrl* url) {
    struct NetAddress addresses[NET_MOST_ADDRESSES];
    int count;

    is_secure = url->is_secure;
    enum NetResult result = net_find_addresses(url->host, addresses, &count);
    for (int i = 0; result == NET_OK && i < count; i++) {
        bool is_last = i == count - 1;
        uint32_t limit = is_last ? 0 : NET_HURRY;
        enum NetResult problem = is_secure ? tls_connect(addresses[i], url->port, limit, url->host) : tcp_connect(addresses[i], url->port, limit);

        if (problem == NET_OK || is_last || !net_should_try_next(addresses[i], problem)) {
            return problem;
        }
        close();
    }
    return result;
}

// ---- Sending ----

static bool add_text(char* text, size_t size, size_t* length, const char* more) {
    size_t more_length = strlen(more);

    if (*length + more_length >= size) {
        return false;
    }
    memcpy(text + *length, more, more_length + 1);
    *length += more_length;
    return true;
}

// Like ":8080", or nothing for the usual one.
static void write_port(const struct HttpUrl* url, char port[7]) {
    port[0] = '\0';
    if (url->port != (url->is_secure ? 443 : 80)) {
        char digits[5];
        int count = 0;
        int i = 0;

        for (uint32_t left = url->port; left > 0; left /= 10) {
            digits[count++] = '0' + left % 10;
        }
        port[i++] = ':';
        while (count > 0) {
            port[i++] = digits[--count];
        }
        port[i] = '\0';
    }
}

static const char* send_request(const struct HttpUrl* url) {
    static char text[HTTP_HOST_SIZE + HTTP_PATH_SIZE + 200];
    char port[7];
    size_t length = 0;

    write_port(url, port);
    bool fits = add_text(text, sizeof(text), &length, "GET ")
        && add_text(text, sizeof(text), &length, url->path)
        && add_text(text, sizeof(text), &length, " HTTP/1.1\r\nHost: ")
        && add_text(text, sizeof(text), &length, url->host)
        && add_text(text, sizeof(text), &length, port)
        && add_text(text, sizeof(text), &length, "\r\nUser-Agent: Folf-OS\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");
    if (!fits) {
        return "the address is too long";
    }

    enum NetResult result = is_secure ? tls_send((const uint8_t*) text, length) : tcp_send((const uint8_t*) text, length);
    return result == NET_OK ? NULL : net_error(result);
}

// ---- Receiving ----

// Make sure there is something in received, unless everything has been sent.
static const char* fill() {
    uint64_t start = timer_ms();

    while (position == available && !is_ended) {
        uint64_t until = timer_ms() + 100;
        enum NetResult result = is_secure ? tls_receive(until, received, sizeof(received), &available)
            : tcp_receive(until, received, sizeof(received), &available);

        position = 0;
        if (net_is_stopped()) {
            return net_error(NET_STOPPED);
        }
        if (result == NET_OK) {
            is_ended = available == 0;
        } else if (result != NET_TIMEOUT || timer_ms() - start >= SILENCE_TIMEOUT) {
            return net_error(result);
        }
    }

    return NULL;
}

// Read a line without its end. What doesn't fit is left out.
static const char* read_line(char line[LINE_SIZE]) {
    size_t length = 0;

    while (1) {
        const char* problem = fill();
        if (problem != NULL) {
            return problem;
        }
        if (is_ended) {
            return BAD_ANSWER;
        }

        char character = received[position++];
        if (character == '\n') {
            break;
        }
        if (length < LINE_SIZE - 1) {
            line[length++] = character;
        }
    }

    if (length > 0 && line[length - 1] == '\r') {
        length--;
    }
    line[length] = '\0';
    return NULL;
}

// If this line is the header with this name, get its value.
static const char* get_value(const char* line, const char* name) {
    if (!starts_with(line, name)) {
        return NULL;
    }

    line += strlen(name);
    while (*line == ' ' || *line == '\t') {
        line++;
    }
    return line;
}

static bool read_length(const char* text, uint64_t* length) {
    uint64_t value = 0;
    int digits = 0;

    while (is_digit(*text) && digits < 18) {
        value = value * 10 + (*text++ - '0');
        digits++;
    }
    while (*text == ' ') {
        text++;
    }

    *length = value;
    return digits > 0 && *text == '\0';
}

static const char* read_header(struct Answer* answer) {
    static char line[LINE_SIZE];

    memset(answer, 0, sizeof(*answer));
    const char* problem = read_line(line);
    if (problem != NULL) {
        return problem;
    }

    // "HTTP/1.1 200 OK"
    if (!starts_with(line, "http/1.") || !is_digit(line[7]) || line[8] != ' '
        || !is_digit(line[9]) || !is_digit(line[10]) || !is_digit(line[11])) {
        return BAD_ANSWER;
    }
    answer->status = (line[9] - '0') * 100 + (line[10] - '0') * 10 + (line[11] - '0');

    for (int i = 0; i < MAX_HEADER_LINES; i++) {
        const char* value;

        problem = read_line(line);
        if (problem != NULL) {
            return problem;
        }
        if (line[0] == '\0') {
            return NULL;
        }

        if ((value = get_value(line, "content-length:")) != NULL) {
            uint64_t length;

            if (!read_length(value, &length) || (answer->has_length && length != answer->length)) {
                return BAD_ANSWER;
            }
            answer->has_length = true;
            answer->length = length;
        } else if ((value = get_value(line, "transfer-encoding:")) != NULL) {
            if (!same_name(value, "chunked")) {
                return "the server sends the file in a way Folf-OS doesn't know";
            }
            answer->is_chunked = true;
        } else if ((value = get_value(line, "content-encoding:")) != NULL) {
            if (!same_name(value, "identity")) {
                return "the server only has a compressed version";
            }
        } else if ((value = get_value(line, "content-type:")) != NULL) {
            size_t length = strlen(value);

            if (length > sizeof(answer->type) - 1) {
                length = sizeof(answer->type) - 1;
            }
            memcpy(answer->type, value, length);
            answer->type[length] = '\0';
        } else if ((value = get_value(line, "location:")) != NULL) {
            memcpy(answer->forward, value, strlen(value) + 1);
        }
    }

    return BAD_ANSWER;
}

// Pass on an exact number of bytes.
static const char* take_bytes(uint64_t length) {
    while (length > 0) {
        const char* problem = fill();
        if (problem != NULL) {
            return problem;
        }
        if (is_ended) {
            return "the server stopped halfway";
        }

        uint32_t size = available - position;
        if (size > length) {
            size = length;
        }
        problem = handlers->take(received + position, size);
        if (problem != NULL) {
            return problem;
        }
        position += size;
        length -= size;
    }

    return NULL;
}

// The file comes in pieces, each after a line with its size in hexadecimal. A
// size of 0 is the end.
static const char* take_chunks() {
    static char line[LINE_SIZE];

    while (1) {
        uint64_t size = 0;
        int digits = 0;

        const char* problem = read_line(line);
        if (problem != NULL) {
            return problem;
        }
        while (digits < 9) {
            char character = to_lower(line[digits]);

            if (is_digit(character)) {
                size = size * 16 + (character - '0');
            } else if (character >= 'a' && character <= 'f') {
                size = size * 16 + (character - 'a' + 10);
            } else {
                break;
            }
            digits++;
        }
        char next = line[digits];
        if (digits == 0 || (next != '\0' && next != ';' && next != ' ')) {
            return BAD_ANSWER;
        }
        if (size == 0) {
            return NULL; // more headers may follow, but we don't need them
        }

        problem = take_bytes(size);
        if (problem == NULL) {
            problem = read_line(line);
        }
        if (problem != NULL) {
            return problem;
        }
        if (line[0] != '\0') {
            return BAD_ANSWER;
        }
    }
}

static const char* take_rest() {
    while (1) {
        const char* problem = fill();
        if (problem != NULL || is_ended) {
            return problem;
        }
        problem = take_bytes(available - position);
        if (problem != NULL) {
            return problem;
        }
    }
}

static const char* explain_status(int status) {
    static char text[] = "the server answered with error 000";

    if (status == 404) {
        return "the server doesn't have this file";
    }
    for (int i = 0; i < 3; i++) {
        text[sizeof(text) - 2 - i] = '0' + status % 10;
        status /= 10;
    }
    return text;
}

// ---- Downloading ----

// If the file is somewhere else, only answer->forward is filled in.
static const char* get_once(const struct HttpUrl* url, struct Answer* answer) {
    const char* problem = send_request(url);
    if (problem != NULL) {
        return problem;
    }

    // 1xx means the real answer comes later
    for (int i = 0; i < 5; i++) {
        problem = read_header(answer);
        if (problem != NULL || answer->status >= 200) {
            break;
        }
    }
    if (problem != NULL) {
        return problem;
    }

    int status = answer->status;
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        return answer->forward[0] != '\0' ? NULL : BAD_ANSWER;
    }
    answer->forward[0] = '\0';
    if (status != 200) {
        return explain_status(status);
    }

    if (answer->is_chunked) {
        return take_chunks();
    }
    return answer->has_length ? take_bytes(answer->length) : take_rest();
}

static const char* get_forwarded() {
    for (int i = 0; i <= MAX_FORWARDS; i++) {
        enum NetResult result = connect(&last_url);
        if (result != NET_OK) {
            close();
            return net_error(result);
        }

        position = 0;
        available = 0;
        is_ended = false;
        const char* problem = get_once(&last_url, &last_answer);
        close();
        if (problem != NULL || last_answer.forward[0] == '\0') {
            return problem;
        }

        static char text[HTTP_HOST_SIZE + LINE_SIZE];
        size_t length = 0;

        // a forward can leave out what stays the same: https: or http:, and the server
        if (last_answer.forward[0] == '/' && last_answer.forward[1] != '/') {
            static struct HttpUrl next;

            if (!add_text(text, sizeof(text), &length, last_url.host) || !add_text(text, sizeof(text), &length, last_answer.forward)) {
                return "the address is too long";
            }
            problem = http_read_url(text, &next);
            next.port = last_url.port;
            next.is_secure = last_url.is_secure;
            last_url = next;
        } else if (last_answer.forward[0] == '/') {
            // this always fits, because a line is shorter
            add_text(text, sizeof(text), &length, last_url.is_secure ? "https:" : "http:");
            add_text(text, sizeof(text), &length, last_answer.forward);
            problem = http_read_url(text, &last_url);
        } else if (starts_with(last_answer.forward, "http")) {
            problem = http_read_url(last_answer.forward, &last_url);
            if (problem == NULL && is_secure && !last_url.is_secure) {
                problem = "the server wants to continue without HTTPS";
            }
        } else {
            problem = BAD_ANSWER;
        }
        if (problem != NULL) {
            return problem;
        }
    }

    return "the server keeps sending us somewhere else";
}

const char* http_get(const struct HttpUrl* url, const struct HttpHandlers* new_handlers) {
    last_url = *url;
    handlers = new_handlers;

    net_set_stop(handlers->should_stop);
    const char* problem = get_forwarded();
    net_set_stop(NULL);
    return problem;
}

void http_last_address(char* text, size_t size) {
    char port[7];
    size_t length = 0;

    write_port(&last_url, port);
    text[0] = '\0';
    if (!add_text(text, size, &length, last_url.is_secure ? "https://" : "http://") || !add_text(text, size, &length, last_url.host)
        || !add_text(text, size, &length, port) || !add_text(text, size, &length, last_url.path)) {
        text[0] = '\0';
    }
}

const char* http_last_type() {
    return last_answer.type;
}
