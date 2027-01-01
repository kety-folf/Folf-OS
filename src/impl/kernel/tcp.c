#include "tcp.h"
#include "bytes.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// Both sides number every byte they send. The receiver answers with the number
// it expects next, and the sender sends again what isn't confirmed in time. The
// numbers start somewhere random and wrap around, so always compare them with
// distance().

#define HEADER_SIZE 20
#define OUR_MAX_SEGMENT 1460 // what fits in an Ethernet packet
#define DEFAULT_MAX_SEGMENT 536 // if the other side doesn't say

#define FLAG_END 1
#define FLAG_START 2
#define FLAG_RESET 4
#define FLAG_PUSH 8
#define FLAG_CONFIRM 16

#define OPTION_END 0
#define OPTION_NOTHING 1
#define OPTION_MAX_SEGMENT 2

#define BUFFER_SIZE 65536 // must be a power of 2
#define MAX_WINDOW 65000
#define MAX_CONFIRMS 4
#define FIRST_WAIT 1000
#define CONNECT_TRIES 4
#define SEND_TRIES 5

enum State {
    CLOSED,
    CONNECTING,
    OPEN,
};

static struct {
    enum State state;
    enum NetResult problem; // why it was closed
    uint32_t address;
    uint16_t our_port;
    uint16_t their_port;

    uint32_t confirmed; // everything we sent before this has arrived
    uint32_t send_next;
    uint32_t their_window; // how much they have room for
    uint32_t max_segment;

    uint32_t read_next; // the oldest byte in the buffer
    uint32_t receive_next; // the first byte we don't have
    uint32_t window_end; // what we last told them we have room for
    int confirms_wanted;

    // One part that came too early, because something before it was lost.
    // Empty if these are the same.
    uint32_t early_start;
    uint32_t early_end;

    bool has_end; // do we know where their data ends?
    uint32_t end_at;
    bool is_ended; // and do we have everything up to there?
} tcp;

// A byte's place is its number, divided by the size.
static uint8_t buffer[BUFFER_SIZE];

static int32_t distance(uint32_t from, uint32_t to) {
    return (int32_t) (to - from);
}

static uint32_t smallest(uint32_t a, uint32_t b) {
    return a < b ? a : b;
}

static uint32_t get_window() {
    uint32_t used = tcp.receive_next - tcp.read_next;

    return used < MAX_WINDOW ? MAX_WINDOW - used : 0;
}

static void close_with(enum NetResult problem) {
    tcp.state = CLOSED;
    tcp.problem = problem;
}

// ---- Sending ----

static enum NetResult send_packet(uint8_t flags, uint32_t number, const uint8_t* data, uint32_t length) {
    static uint8_t packet[HEADER_SIZE + OUR_MAX_SEGMENT];
    uint32_t header = HEADER_SIZE;

    memset(packet, 0, HEADER_SIZE);
    set16(packet, tcp.our_port);
    set16(packet + 2, tcp.their_port);
    set32(packet + 4, number);
    if (flags & FLAG_CONFIRM) {
        set32(packet + 8, tcp.receive_next);
    }
    if (flags & FLAG_START) {
        packet[header++] = OPTION_MAX_SEGMENT;
        packet[header++] = 4;
        set16(packet + header, OUR_MAX_SEGMENT);
        header += 2;
    }
    packet[12] = header / 4 << 4;
    packet[13] = flags;
    set16(packet + 14, get_window());
    tcp.window_end = tcp.receive_next + get_window();

    if (length > 0) {
        memcpy(packet + header, data, length);
    }
    return net_send(tcp.address, PROTOCOL_TCP, packet, header + length, 16);
}

// Deal with what has arrived, and confirm it.
static void update() {
    net_poll();

    for (int i = 0; i < MAX_CONFIRMS && tcp.confirms_wanted > 0 && tcp.state == OPEN; i++) {
        tcp.confirms_wanted--;
        send_packet(FLAG_CONFIRM, tcp.send_next, NULL, 0);
    }
    tcp.confirms_wanted = 0;
}

// ---- Receiving ----
// This all comes from the network, so nothing in it can be trusted.

static void store(uint32_t number, const uint8_t* data, uint32_t length) {
    uint32_t place = number % BUFFER_SIZE;
    uint32_t first = smallest(length, BUFFER_SIZE - place);

    memcpy(buffer + place, data, first);
    memcpy(buffer, data + first, length - first);
}

static uint32_t find_max_segment(const uint8_t* packet, uint32_t header) {
    uint32_t i = HEADER_SIZE;

    while (i < header && packet[i] != OPTION_END) {
        if (packet[i] == OPTION_NOTHING) {
            i++;
            continue;
        }
        if (i + 1 >= header || packet[i + 1] < 2 || i + packet[i + 1] > header) {
            break;
        }
        if (packet[i] == OPTION_MAX_SEGMENT && packet[i + 1] == 4) {
            uint32_t size = get16(packet + i + 2);
            return size < 64 ? 64 : smallest(size, OUR_MAX_SEGMENT);
        }
        i += packet[i + 1];
    }

    return DEFAULT_MAX_SEGMENT;
}

static void finish_connecting(const uint8_t* packet, uint32_t header) {
    uint8_t flags = packet[13];

    // only believe an answer to what we sent
    if (!(flags & FLAG_CONFIRM) || get32(packet + 8) != tcp.send_next) {
        return;
    }
    if (flags & FLAG_RESET) {
        close_with(NET_REFUSED);
        return;
    }
    if (!(flags & FLAG_START)) {
        return;
    }

    tcp.receive_next = get32(packet + 4) + 1;
    tcp.read_next = tcp.receive_next;
    tcp.early_start = tcp.receive_next;
    tcp.early_end = tcp.receive_next;
    tcp.confirmed = tcp.send_next;
    tcp.their_window = get16(packet + 14);
    tcp.max_segment = find_max_segment(packet, header);
    tcp.confirms_wanted = 1;
    tcp.state = OPEN;
}

static void receive_data(uint32_t number, const uint8_t* data, uint32_t length) {
    int32_t offset = distance(tcp.receive_next, number);
    uint32_t window = get_window();

    // cut off what we already have, and what we have no room for
    if (offset < 0) {
        uint32_t known = -(uint32_t) offset;
        if (known >= length) {
            return;
        }
        data += known;
        length -= known;
        offset = 0;
    }
    if ((uint32_t) offset >= window) {
        return;
    }
    length = smallest(length, window - offset);
    if (length == 0) {
        return;
    }

    uint32_t start = tcp.receive_next + offset;
    uint32_t end = start + length;
    bool has_early = tcp.early_start != tcp.early_end;

    if (offset > 0) {
        // Too early. Keep it if it is the only such part, or touches it.
        if (has_early && (distance(start, tcp.early_end) < 0 || distance(tcp.early_start, end) < 0)) {
            return;
        }
        store(start, data, length);
        if (!has_early || distance(start, tcp.early_start) > 0) {
            tcp.early_start = start;
        }
        if (!has_early || distance(tcp.early_end, end) > 0) {
            tcp.early_end = end;
        }
        return;
    }

    store(start, data, length);
    tcp.receive_next = end;
    if (has_early && distance(tcp.early_start, end) >= 0) {
        // the gap is filled
        if (distance(end, tcp.early_end) > 0) {
            tcp.receive_next = tcp.early_end;
        }
        tcp.early_start = tcp.early_end;
    }
}

void tcp_packet(uint32_t from, const uint8_t* packet, uint32_t length) {
    if (tcp.state == CLOSED || length < HEADER_SIZE || from != tcp.address
        || get16(packet) != tcp.their_port || get16(packet + 2) != tcp.our_port) {
        return;
    }

    uint32_t header = (packet[12] >> 4) * 4;
    if (header < HEADER_SIZE || header > length) {
        return;
    }
    if (tcp.state == CONNECTING) {
        finish_connecting(packet, header);
        return;
    }

    uint8_t flags = packet[13];
    uint32_t number = get32(packet + 4);
    uint32_t confirm = get32(packet + 8);
    uint32_t data_length = length - header;
    int32_t offset = distance(tcp.receive_next, number);

    // Someone guessing numbers must not be able to end the connection. If the
    // number is wrong, our answer makes the real other side send a right one.
    if (flags & FLAG_RESET) {
        if (offset == 0) {
            close_with(NET_CLOSED);
        } else if (offset > 0 && (uint32_t) offset < get_window()) {
            tcp.confirms_wanted++;
        }
        return;
    }
    if (flags & FLAG_START) {
        tcp.confirms_wanted++;
        return;
    }
    if (!(flags & FLAG_CONFIRM) || distance(tcp.send_next, confirm) > 0) {
        return;
    }

    if (distance(tcp.confirmed, confirm) >= 0) {
        tcp.confirmed = confirm;
        tcp.their_window = get16(packet + 14);
    }

    if (offset != 0) {
        // Something is missing, or came twice. They count these answers to
        // notice quickly.
        tcp.confirms_wanted++;
    } else if ((data_length > 0 || (flags & FLAG_END)) && tcp.confirms_wanted == 0) {
        tcp.confirms_wanted = 1;
    }

    if (tcp.is_ended) {
        return;
    }
    if ((flags & FLAG_END) && !tcp.has_end) {
        int32_t end = distance(tcp.receive_next, number + data_length);

        if (end >= 0 && (uint32_t) end <= get_window()) {
            tcp.has_end = true;
            tcp.end_at = number + data_length;
        }
    }

    receive_data(number, packet + header, data_length);
    if (tcp.has_end && tcp.receive_next == tcp.end_at) {
        tcp.receive_next++; // the end counts as one byte
        tcp.is_ended = true;
    }
}

// ---- Things to use ----

enum NetResult tcp_connect(uint32_t address, uint16_t port) {
    memset(&tcp, 0, sizeof(tcp));
    tcp.address = address;
    tcp.their_port = port;
    tcp.our_port = 49152 + net_random() % 16384;
    tcp.confirmed = net_random();
    tcp.send_next = tcp.confirmed + 1; // starting counts as one byte
    tcp.state = CONNECTING;

    for (int i = 0; i < CONNECT_TRIES; i++) {
        enum NetResult result = send_packet(FLAG_START, tcp.confirmed, NULL, 0);
        if (result != NET_OK) {
            close_with(result);
            return result;
        }

        uint64_t until = timer_ms() + (FIRST_WAIT << i);
        while (tcp.state == CONNECTING && timer_ms() < until) {
            if (net_is_stopped()) {
                close_with(NET_STOPPED);
                return NET_STOPPED;
            }
            timer_rest();
            update();
        }
        if (tcp.state != CONNECTING) {
            return tcp.state == OPEN ? NET_OK : tcp.problem;
        }
    }

    close_with(NET_TIMEOUT);
    return NET_TIMEOUT;
}

enum NetResult tcp_send(const uint8_t* data, uint32_t length) {
    uint32_t end = tcp.confirmed + length;
    int tries = 0;

    while (tcp.state == OPEN && tcp.confirmed != end) {
        uint32_t start = tcp.confirmed;
        uint32_t left = end - start;
        // without room, keep trying one byte to hear when there is
        uint32_t size = smallest(smallest(left, tcp.max_segment), tcp.their_window > 0 ? tcp.their_window : 1);

        if (distance(tcp.send_next, start + size) > 0) {
            tcp.send_next = start + size;
        }
        enum NetResult result = send_packet(FLAG_CONFIRM | FLAG_PUSH, start, data + length - left, size);
        if (result != NET_OK) {
            close_with(result);
            break;
        }

        uint64_t until = timer_ms() + (FIRST_WAIT << tries);
        while (tcp.state == OPEN && tcp.confirmed == start && timer_ms() < until) {
            if (net_is_stopped()) {
                return NET_STOPPED;
            }
            timer_rest();
            update();
        }

        tries = tcp.confirmed == start ? tries + 1 : 0;
        if (tries == SEND_TRIES) {
            close_with(NET_TIMEOUT);
        }
    }

    return tcp.state == OPEN ? NET_OK : tcp.problem;
}

enum NetResult tcp_receive(uint64_t until, uint8_t* data, uint32_t size, uint32_t* length) {
    *length = 0;

    while (1) {
        update();

        uint32_t available = tcp.receive_next - tcp.read_next - (tcp.is_ended ? 1 : 0);
        if (available > 0) {
            uint32_t place = tcp.read_next % BUFFER_SIZE;

            *length = smallest(available, size);
            uint32_t first = smallest(*length, BUFFER_SIZE - place);
            memcpy(data, buffer + place, first);
            memcpy(data + first, buffer, *length - first);
            tcp.read_next += *length;

            // tell them when there is a lot more room again
            uint32_t window_end = tcp.receive_next + get_window();
            if (distance(tcp.window_end, window_end) >= MAX_WINDOW / 2 && tcp.confirms_wanted == 0) {
                tcp.confirms_wanted = 1;
            }
            return NET_OK;
        }

        if (tcp.is_ended) {
            return NET_OK;
        }
        if (tcp.state != OPEN) {
            return tcp.problem;
        }
        if (timer_ms() >= until) {
            return NET_TIMEOUT;
        }
        if (net_is_stopped()) {
            return NET_STOPPED;
        }
        timer_rest();
    }
}

void tcp_close() {
    if (tcp.state == OPEN && !tcp.is_ended) {
        // they may still be sending, so tell them to stop
        send_packet(FLAG_RESET | FLAG_CONFIRM, tcp.send_next, NULL, 0);
    } else if (tcp.state == OPEN) {
        uint32_t number = tcp.send_next++;

        for (int i = 0; i < 3 && tcp.state == OPEN && tcp.confirmed != tcp.send_next; i++) {
            uint64_t until = timer_ms() + FIRST_WAIT / 2;

            send_packet(FLAG_END | FLAG_CONFIRM, number, NULL, 0);
            while (tcp.state == OPEN && tcp.confirmed != tcp.send_next && timer_ms() < until) {
                timer_rest();
                update();
            }
        }
    }

    close_with(NET_CLOSED);
}
