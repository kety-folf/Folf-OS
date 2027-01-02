#include "connections.h"
#include "firewall.h"
#include "bytes.h"
#include "memory.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// Both sides number every byte they send. The receiver answers with the number
// it expects next, and the sender sends again what isn't confirmed in time. The
// numbers start somewhere random and wrap around, so always compare them with
// distance().

#define MAX_CONNECTIONS 64

#define HEADER_SIZE 20
#define OUR_MAX_SEGMENT 1460 // what fits in an Ethernet packet
#define OUR_MAX_SEGMENT_IP6 1440 // which has a bigger header
#define DEFAULT_MAX_SEGMENT 536 // if the other side doesn't say
#define DEFAULT_MAX_SEGMENT_IP6 1220

#define FLAG_END 1
#define FLAG_START 2
#define FLAG_RESET 4
#define FLAG_PUSH 8
#define FLAG_CONFIRM 16

#define OPTION_END 0
#define OPTION_NOTHING 1
#define OPTION_MAX_SEGMENT 2

#define MAX_WINDOW 65000
#define MAX_CONFIRMS 4
#define CONNECT_TRIES 4
#define SEND_TRIES 8
#define REPEATS_IF_LOST 3 // this many equal answers mean that a packet was lost

// Times in ms
#define FIRST_WAIT 1000
#define LEAST_WAIT 200
#define MOST_WAIT 16000
#define KEEP_TIME 2000 // after the end, to answer if the last packet was lost
#define END_TIME 60000 // how long the other side may take to end too

struct Connection {
    enum ConnectionState state;
    enum NetResult problem; // why it was lost
    bool is_visitor; // they started it
    struct Connection* listener; // until it is accepted
    int room; // for visitors
    uint32_t num_visitors; // that ever came
    uint8_t families; // for visitors
    struct NetAddress our_address;
    struct NetAddress their_address;
    uint16_t our_port;
    uint16_t their_port;

    // Nobody uses it any more, but the other side must still hear something.
    bool is_left;
    uint64_t left_until;

    // What we send. A byte's place in the buffer is its number, divided by the size.
    uint8_t* outgoing;
    uint32_t confirmed; // everything before this has arrived
    uint32_t send_next;
    uint32_t sent_most; // the end of what was ever sent
    uint32_t send_end; // the end of what we have
    bool is_ending; // then the end counts as one more byte
    uint32_t their_window; // how much they have room for
    uint32_t max_segment;
    uint32_t allowed; // how much the network seems to have room for
    uint32_t allowed_fast; // until this, it can grow quickly
    int repeats;

    // When to send again
    uint64_t sent_at;
    uint32_t wait;
    int tries;
    bool is_timing; // how long does an answer take?
    uint32_t timed_number;
    uint64_t timed_at;
    uint32_t usual_time; // 0 if not known yet
    uint32_t variation;

    // What we receive
    uint8_t* incoming;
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
};

static struct Connection* connections[MAX_CONNECTIONS];

static int32_t distance(uint32_t from, uint32_t to) {
    return (int32_t) (to - from);
}

static uint32_t smallest(uint32_t a, uint32_t b) {
    return a < b ? a : b;
}

static uint32_t largest(uint32_t a, uint32_t b) {
    return a > b ? a : b;
}

static uint32_t get_window(const struct Connection* connection) {
    uint32_t used = connection->receive_next - connection->read_next;

    return used < MAX_WINDOW ? MAX_WINDOW - used : 0;
}

static void lose(struct Connection* connection, enum NetResult problem) {
    if (connection->state != CONNECTION_LOST) {
        connection->state = CONNECTION_LOST;
        connection->problem = problem;
    }
}

// ---- Buffers ----

static void copy_in(uint8_t* buffer, uint32_t number, const uint8_t* data, uint32_t length) {
    uint32_t place = number % CONNECTION_ROOM;
    uint32_t first = smallest(length, CONNECTION_ROOM - place);

    memcpy(buffer + place, data, first);
    memcpy(buffer, data + first, length - first);
}

static void copy_out(const uint8_t* buffer, uint32_t number, uint8_t* data, uint32_t length) {
    uint32_t place = number % CONNECTION_ROOM;
    uint32_t first = smallest(length, CONNECTION_ROOM - place);

    memcpy(data, buffer + place, first);
    memcpy(data + first, buffer, length - first);
}

// ---- Making and removing ----

static void remove(struct Connection* connection) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        if (connections[i] == connection) {
            connections[i] = NULL;
        }
    }
    memory_free(connection->outgoing);
    memory_free(connection->incoming);
    memory_free(connection);
}

static int find_place() {
    int oldest = -1;

    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        if (connections[i] == NULL) {
            return i;
        }
        if (connections[i]->is_left && (oldest < 0 || connections[i]->left_until < connections[oldest]->left_until)) {
            oldest = i;
        }
    }
    if (oldest >= 0) {
        remove(connections[oldest]);
    }
    return oldest;
}

static struct Connection* make(enum ConnectionState state) {
    int place = find_place();
    struct Connection* connection = place < 0 ? NULL : memory_alloc(sizeof(*connection));

    if (connection == NULL) {
        return NULL;
    }
    memset(connection, 0, sizeof(*connection));
    connection->state = state;
    if (state != CONNECTION_LISTENING) {
        connection->outgoing = memory_alloc(CONNECTION_ROOM);
        connection->incoming = memory_alloc(CONNECTION_ROOM);
        if (connection->outgoing == NULL || connection->incoming == NULL) {
            remove(connection);
            return NULL;
        }
        connection->confirmed = net_random();
        connection->send_next = connection->confirmed;
        connection->sent_most = connection->confirmed;
        connection->send_end = connection->confirmed + 1; // starting counts as one byte
        connection->wait = FIRST_WAIT;
    }
    connections[place] = connection;
    return connection;
}

void connections_init() {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        if (connections[i] != NULL) {
            remove(connections[i]);
        }
    }
}

// Only one listener can have a port. Other connections may still be using it, after
// a server was started again.
static bool find_port(uint16_t port, bool is_listener, uint8_t families) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        if (connections[i] != NULL && connections[i]->our_port == port
            && (!is_listener || (connections[i]->state == CONNECTION_LISTENING && (connections[i]->families & families)))) {
            return true;
        }
    }

    return false;
}

bool connection_is_port_used(uint16_t port, uint8_t families) {
    return find_port(port, true, families);
}

uint16_t connection_choose_port() {
    uint16_t port;

    do {
        port = 49152 + net_random() % 16384;
    } while (find_port(port, false, NET_BOTH));
    return port;
}

// ---- Sending ----

// Returns NET_WAITING if the packet couldn't be sent yet.
static enum NetResult send_packet(struct Connection* connection, uint8_t flags, uint32_t number, uint32_t length) {
    static uint8_t packet[HEADER_SIZE + 4 + OUR_MAX_SEGMENT];
    uint32_t header = HEADER_SIZE;

    memset(packet, 0, HEADER_SIZE);
    set16(packet, connection->our_port);
    set16(packet + 2, connection->their_port);
    set32(packet + 4, number);
    if (flags & FLAG_CONFIRM) {
        set32(packet + 8, connection->receive_next);
    }
    if (flags & FLAG_START) {
        packet[header++] = OPTION_MAX_SEGMENT;
        packet[header++] = 4;
        set16(packet + header, net_is_v4(connection->their_address) ? OUR_MAX_SEGMENT : OUR_MAX_SEGMENT_IP6);
        header += 2;
    }
    packet[12] = header / 4 << 4;
    packet[13] = flags;
    set16(packet + 14, get_window(connection));
    if (length > 0) {
        copy_out(connection->outgoing, number, packet + header, length);
    }

    enum NetResult result = net_try_send(connection->our_address, connection->their_address, PROTOCOL_TCP, packet, header + length, 16);
    if (result == NET_OK) {
        connection->window_end = connection->receive_next + get_window(connection);
    } else if (result != NET_WAITING) {
        lose(connection, result);
    }
    return result;
}

// Tell someone that nothing is listening there.
static void refuse(struct NetAddress from, struct NetAddress to, const uint8_t* packet) {
    uint8_t answer[HEADER_SIZE] = { 0 };

    set16(answer, get16(packet + 2));
    set16(answer + 2, get16(packet));
    set32(answer + 8, get32(packet + 4) + 1);
    answer[12] = HEADER_SIZE / 4 << 4;
    answer[13] = FLAG_RESET | FLAG_CONFIRM;
    net_try_send(to, from, PROTOCOL_TCP, answer, sizeof(answer), 16);
}

static void send_start(struct Connection* connection) {
    if (connection->tries > 0 && timer_ms() - connection->sent_at < connection->wait) {
        return;
    }
    if (connection->tries == CONNECT_TRIES) {
        lose(connection, NET_TIMEOUT);
        return;
    }

    uint8_t flags = connection->is_visitor ? FLAG_START | FLAG_CONFIRM : FLAG_START;
    connection->send_next = connection->confirmed + 1;
    connection->sent_most = connection->send_next;
    if (send_packet(connection, flags, connection->confirmed, 0) == NET_OK) {
        connection->sent_at = timer_ms();
        connection->wait = FIRST_WAIT << connection->tries;
        connection->tries++;
    }
}

// The end of everything we ever want to send. Our own end counts as a byte.
static uint32_t get_last(const struct Connection* connection) {
    return connection->send_end + (connection->is_ending ? 1 : 0);
}

// Nothing was confirmed for too long, so start again from there.
static void send_again(struct Connection* connection) {
    if (connection->tries == SEND_TRIES) {
        lose(connection, NET_TIMEOUT);
        return;
    }
    connection->tries++;
    connection->allowed_fast = largest((connection->send_next - connection->confirmed) / 2, 2 * connection->max_segment);
    connection->allowed = connection->max_segment;
    connection->send_next = connection->confirmed;
    connection->wait = smallest(connection->wait * 2, MOST_WAIT);
    connection->is_timing = false;
}

static void send_data(struct Connection* connection) {
    if (connection->send_next != connection->confirmed && timer_ms() - connection->sent_at >= connection->wait) {
        send_again(connection);
    }

    while (connection->state == CONNECTION_OPEN && connection->send_next != get_last(connection)) {
        uint32_t on_the_way = connection->send_next - connection->confirmed;
        uint32_t window = smallest(connection->their_window, connection->allowed);
        uint32_t room = window > on_the_way ? window - on_the_way : 0;
        uint32_t left = distance(connection->send_next, connection->send_end) > 0 ? connection->send_end - connection->send_next : 0;

        // without room, keep trying one byte to hear when there is
        if (connection->their_window == 0 && on_the_way == 0) {
            room = 1;
        }
        uint32_t length = smallest(smallest(left, room), connection->max_segment);
        // small packets are a waste if there is more
        if ((length == 0 && left > 0) || (length < left && length < connection->max_segment && on_the_way > 0)) {
            return;
        }

        bool has_end = connection->is_ending && length == left;
        uint8_t flags = FLAG_CONFIRM | (length > 0 ? FLAG_PUSH : 0) | (has_end ? FLAG_END : 0);
        if (send_packet(connection, flags, connection->send_next, length) != NET_OK) {
            return;
        }
        if (on_the_way == 0) {
            connection->sent_at = timer_ms();
        }
        connection->send_next += length + (has_end ? 1 : 0);
        connection->confirms_wanted = 0;
        if (distance(connection->sent_most, connection->send_next) > 0) {
            connection->sent_most = connection->send_next;
            if (!connection->is_timing) {
                connection->is_timing = true;
                connection->timed_number = connection->send_next;
                connection->timed_at = timer_ms();
            }
        }
    }
}

// True if the other side knows everything it has to know.
static bool is_finished(const struct Connection* connection) {
    return connection->state == CONNECTION_LOST || timer_ms() >= connection->left_until;
}

static void work(struct Connection* connection) {
    if (connection->state == CONNECTION_STARTING) {
        send_start(connection);
    }
    if (connection->state == CONNECTION_OPEN) {
        // several equal ones tell them that something was lost
        for (int i = 0; i < MAX_CONFIRMS && connection->confirms_wanted > 1; i++) {
            connection->confirms_wanted--;
            send_packet(connection, FLAG_CONFIRM, connection->send_next, 0);
        }
        send_data(connection);
    }
    if (connection->state == CONNECTION_OPEN && connection->confirms_wanted > 0
        && send_packet(connection, FLAG_CONFIRM, connection->send_next, 0) != NET_WAITING) {
        connection->confirms_wanted = 0;
    }
}

void connections_work() {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        struct Connection* connection = connections[i];

        if (connection == NULL || connection->state == CONNECTION_LISTENING) {
            continue;
        }
        work(connection);
        if (connection->is_left ? is_finished(connection) : connection->listener != NULL && connection->state == CONNECTION_LOST) {
            remove(connection);
        }
    }
}

// ---- Receiving ----
// This all comes from the network, so nothing in it can be trusted.

static uint32_t find_max_segment(struct NetAddress their_address, const uint8_t* packet, uint32_t header) {
    uint32_t most = net_most_data(their_address) - HEADER_SIZE;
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
            return size < 64 ? 64 : smallest(size, most);
        }
        i += packet[i + 1];
    }

    return net_is_v4(their_address) ? DEFAULT_MAX_SEGMENT : DEFAULT_MAX_SEGMENT_IP6;
}

// Learn from their first packet.
static void take_start(struct Connection* connection, const uint8_t* packet, uint32_t header) {
    connection->receive_next = get32(packet + 4) + 1;
    connection->read_next = connection->receive_next;
    connection->early_start = connection->receive_next;
    connection->early_end = connection->receive_next;
    connection->their_window = get16(packet + 14);
    connection->max_segment = find_max_segment(connection->their_address, packet, header);
    connection->allowed = 4 * connection->max_segment;
    connection->allowed_fast = CONNECTION_ROOM;
}

static void become_open(struct Connection* connection) {
    connection->confirmed = connection->send_next;
    connection->tries = 0;
    connection->wait = FIRST_WAIT;
    connection->state = CONNECTION_OPEN;
    if (connection->listener != NULL) {
        connection->listener->num_visitors++;
    }
}

static void finish_starting(struct Connection* connection, const uint8_t* packet, uint32_t header) {
    uint8_t flags = packet[13];

    // only believe an answer to what we sent
    if (!(flags & FLAG_CONFIRM) || get32(packet + 8) != connection->send_next || connection->tries == 0) {
        return;
    }
    if (flags & FLAG_RESET) {
        lose(connection, NET_REFUSED);
        return;
    }
    if (!(flags & FLAG_START)) {
        return;
    }

    take_start(connection, packet, header);
    become_open(connection);
    connection->confirms_wanted = 1;
}

static void receive_data(struct Connection* connection, uint32_t number, const uint8_t* data, uint32_t length) {
    int32_t offset = distance(connection->receive_next, number);
    uint32_t window = get_window(connection);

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

    uint32_t start = connection->receive_next + offset;
    uint32_t end = start + length;
    bool has_early = connection->early_start != connection->early_end;

    if (offset > 0) {
        // Too early. Keep it if it is the only such part, or touches it.
        if (has_early && (distance(start, connection->early_end) < 0 || distance(connection->early_start, end) < 0)) {
            return;
        }
        copy_in(connection->incoming, start, data, length);
        if (!has_early || distance(start, connection->early_start) > 0) {
            connection->early_start = start;
        }
        if (!has_early || distance(connection->early_end, end) > 0) {
            connection->early_end = end;
        }
        return;
    }

    copy_in(connection->incoming, start, data, length);
    connection->receive_next = end;
    if (has_early && distance(connection->early_start, end) >= 0) {
        // the gap is filled
        if (distance(end, connection->early_end) > 0) {
            connection->receive_next = connection->early_end;
        }
        connection->early_start = connection->early_end;
    }
}

// An answer took this long. Waiting a bit longer than usual is enough next time.
static void learn_time(struct Connection* connection, uint32_t time) {
    if (connection->usual_time == 0) {
        connection->usual_time = time + 1;
        connection->variation = time / 2;
    } else {
        uint32_t difference = time > connection->usual_time ? time - connection->usual_time : connection->usual_time - time;
        connection->variation = (3 * connection->variation + difference) / 4;
        connection->usual_time = (7 * connection->usual_time + time + 7) / 8;
    }
}

// They told us what has arrived.
static void receive_confirm(struct Connection* connection, uint32_t confirm, uint32_t window, bool is_only_confirm) {
    int32_t more = distance(connection->confirmed, confirm);

    if (more < 0) {
        return; // an old packet
    }
    if (more == 0) {
        if (window == 0) {
            connection->tries = 0; // they are still there, just slow
        }
        bool is_repeat = is_only_confirm && window == connection->their_window && connection->send_next != confirm;
        connection->their_window = window;
        if (is_repeat && ++connection->repeats == REPEATS_IF_LOST) {
            uint32_t left = distance(confirm, connection->send_end) > 0 ? connection->send_end - confirm : 0;
            uint32_t length = smallest(smallest(left, connection->max_segment), connection->send_next - confirm);

            connection->allowed_fast = largest((connection->send_next - confirm) / 2, 2 * connection->max_segment);
            connection->allowed = connection->allowed_fast;
            connection->is_timing = false;
            if (length > 0) {
                send_packet(connection, FLAG_CONFIRM | FLAG_PUSH, confirm, length);
            }
        }
        return;
    }

    if (connection->is_timing && distance(connection->timed_number, confirm) >= 0) {
        connection->is_timing = false;
        learn_time(connection, timer_ms() - connection->timed_at);
    }
    connection->confirmed = confirm;
    if (distance(connection->send_next, confirm) > 0) {
        connection->send_next = confirm; // what we wanted to send again had arrived
    }
    connection->their_window = window;
    connection->repeats = 0;
    connection->tries = 0;
    connection->sent_at = timer_ms();
    connection->wait = connection->usual_time == 0 ? FIRST_WAIT
        : smallest(largest(connection->usual_time + 4 * connection->variation, LEAST_WAIT), MOST_WAIT);
    connection->allowed += connection->allowed < connection->allowed_fast ? smallest(more, 2 * connection->max_segment)
        : connection->max_segment * connection->max_segment / connection->allowed + 1;
    connection->allowed = smallest(connection->allowed, CONNECTION_ROOM);
}

static void receive(struct Connection* connection, const uint8_t* packet, uint32_t length, uint32_t header) {
    uint8_t flags = packet[13];
    uint32_t number = get32(packet + 4);
    uint32_t confirm = get32(packet + 8);
    uint32_t data_length = length - header;
    int32_t offset = distance(connection->receive_next, number);

    // Someone guessing numbers must not be able to end the connection. If the
    // number is wrong, our answer makes the real other side send a right one.
    if (flags & FLAG_RESET) {
        if (offset == 0) {
            lose(connection, NET_CLOSED);
        } else if (offset > 0 && (uint32_t) offset < get_window(connection)) {
            connection->confirms_wanted++;
        }
        return;
    }
    if (flags & FLAG_START) {
        connection->confirms_wanted++;
        return;
    }
    if (!(flags & FLAG_CONFIRM) || distance(connection->sent_most, confirm) > 0) {
        return;
    }
    receive_confirm(connection, confirm, get16(packet + 14), data_length == 0 && !(flags & FLAG_END));
    if (connection->state != CONNECTION_OPEN) {
        return;
    }

    if (offset != 0) {
        // Something is missing, or came twice. They count these answers to
        // notice quickly.
        connection->confirms_wanted++;
    } else if ((data_length > 0 || (flags & FLAG_END)) && connection->confirms_wanted == 0) {
        connection->confirms_wanted = 1;
    }

    if (connection->is_ended) {
        return;
    }
    if ((flags & FLAG_END) && !connection->has_end) {
        int32_t end = distance(connection->receive_next, number + data_length);

        if (end >= 0 && (uint32_t) end <= get_window(connection)) {
            connection->has_end = true;
            connection->end_at = number + data_length;
        }
    }

    receive_data(connection, number, packet + header, data_length);
    if (connection->has_end && connection->receive_next == connection->end_at) {
        connection->receive_next++; // the end counts as one byte
        connection->is_ended = true;
    }
}

// Somebody wants to connect to us.
static void receive_visitor(struct Connection* listener, struct NetAddress from, struct NetAddress to, const uint8_t* packet, uint32_t header) {
    int count = 0;

    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        count += connections[i] != NULL && connections[i]->listener == listener;
    }
    // without room, they try again later
    struct Connection* visitor = count < listener->room ? make(CONNECTION_STARTING) : NULL;
    if (visitor == NULL) {
        return;
    }
    visitor->is_visitor = true;
    visitor->listener = listener;
    visitor->our_address = to;
    visitor->their_address = from;
    visitor->our_port = listener->our_port;
    visitor->their_port = get16(packet);
    take_start(visitor, packet, header);
}

static struct Connection* find(struct NetAddress from, struct NetAddress to, uint16_t their_port, uint16_t our_port) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        struct Connection* connection = connections[i];

        if (connection != NULL && connection->state != CONNECTION_LISTENING && connection->state != CONNECTION_LOST
            && net_is_same(connection->their_address, from) && net_is_same(connection->our_address, to)
            && connection->their_port == their_port && connection->our_port == our_port) {
            return connection;
        }
    }

    return NULL;
}

static struct Connection* find_listener(struct NetAddress to, uint16_t port) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        struct Connection* connection = connections[i];

        if (connection != NULL && connection->state == CONNECTION_LISTENING && connection->our_port == port
            && (connection->families & net_kind(to)) && (net_is_none(connection->our_address) || net_is_same(connection->our_address, to))) {
            return connection;
        }
    }

    return NULL;
}

// Only believe this about a packet we really sent, and only if nothing has come back yet.
void connections_unreachable(struct NetAddress from, struct NetAddress to, const uint8_t packet[8]) {
    struct Connection* connection = find(to, from, get16(packet + 2), get16(packet));

    if (connection != NULL && connection->state == CONNECTION_STARTING && !connection->is_visitor && get32(packet + 4) == connection->confirmed) {
        lose(connection, NET_UNREACHABLE);
    }
}

void connections_packet(struct NetAddress from, struct NetAddress to, const uint8_t* packet, uint32_t length) {
    if (length < HEADER_SIZE) {
        return;
    }
    uint32_t header = (packet[12] >> 4) * 4;
    if (header < HEADER_SIZE || header > length) {
        return;
    }

    uint8_t flags = packet[13];
    struct Connection* connection = find(from, to, get16(packet), get16(packet + 2));
    if (connection == NULL) {
        if ((flags & (FLAG_START | FLAG_CONFIRM | FLAG_RESET)) != FLAG_START || get16(packet) == 0) {
            return;
        }
        struct Connection* listener = find_listener(to, get16(packet + 2));
        if (!firewall_lets_in(FIREWALL_TCP, from, get16(packet), get16(packet + 2))) {
            // no answer, so they don't even learn that we are here
            if (listener != NULL) {
                firewall_was_blocked(false, FIREWALL_TCP, from, get16(packet + 2));
            }
        } else if (listener != NULL) {
            receive_visitor(listener, from, to, packet, header);
        } else {
            refuse(from, to, packet);
        }
        return;
    }

    if (connection->state == CONNECTION_STARTING && !connection->is_visitor) {
        finish_starting(connection, packet, header);
        return;
    }
    if (connection->state == CONNECTION_STARTING) {
        if (flags & FLAG_RESET) {
            if (get32(packet + 4) == connection->receive_next) {
                lose(connection, NET_CLOSED);
            }
            return;
        }
        // They didn't get our answer if they start again. Otherwise, only believe those
        // who know the number in it.
        if ((flags & FLAG_START) || !(flags & FLAG_CONFIRM) || connection->tries == 0 || get32(packet + 8) != connection->send_next) {
            return;
        }
        become_open(connection);
    }

    bool was_ended = connection->is_ended;
    uint32_t had = connection->receive_next;
    receive(connection, packet, length, header);
    if (!connection->is_left || connection->state != CONNECTION_OPEN) {
        return;
    }

    // nobody is there to read this any more
    if (connection->receive_next - had > (connection->is_ended && !was_ended ? 1u : 0u)) {
        send_packet(connection, FLAG_RESET | FLAG_CONFIRM, connection->send_next, 0);
        lose(connection, NET_CLOSED);
    } else if (connection->is_ended && connection->confirmed == get_last(connection)) {
        connection->left_until = smallest(connection->left_until - timer_ms(), KEEP_TIME) + timer_ms();
    }
}

// ---- Things to use ----

struct Connection* connection_start(struct NetAddress address, uint16_t port, uint16_t our_port) {
    if (our_port != 0 && (connection_is_port_used(our_port, net_kind(address)) || find(address, net_our_address(address), port, our_port) != NULL)) {
        return NULL;
    }
    struct Connection* connection = make(CONNECTION_STARTING);

    if (connection != NULL) {
        connection->our_address = net_our_address(address);
        connection->their_address = address;
        connection->their_port = port;
        connection->our_port = our_port != 0 ? our_port : connection_choose_port();
        if (!firewall_lets_out(FIREWALL_TCP, address, port)) {
            firewall_was_blocked(true, FIREWALL_TCP, address, port);
            lose(connection, NET_BLOCKED);
        }
    }
    return connection;
}

struct Connection* connection_listen(struct NetAddress address, uint8_t families, uint16_t port, int room) {
    families = net_is_none(address) ? families : net_kind(address);
    if (port != 0 && connection_is_port_used(port, families)) {
        return NULL;
    }
    struct Connection* connection = make(CONNECTION_LISTENING);

    if (connection != NULL) {
        connection->our_address = address;
        connection->families = families;
        connection->our_port = port != 0 ? port : connection_choose_port();
        connection->room = room < 1 ? 1 : room > CONNECTION_MOST_VISITORS ? CONNECTION_MOST_VISITORS : room;
    }
    return connection;
}

static struct Connection* find_visitor(const struct Connection* listener) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        if (connections[i] != NULL && connections[i]->listener == listener && connections[i]->state == CONNECTION_OPEN) {
            return connections[i];
        }
    }

    return NULL;
}

struct Connection* connection_accept(struct Connection* listener) {
    struct Connection* visitor = find_visitor(listener);

    if (visitor != NULL) {
        visitor->listener = NULL;
    }
    return visitor;
}

static uint32_t get_waiting(const struct Connection* connection) {
    return connection->receive_next - connection->read_next - (connection->is_ended ? 1 : 0);
}

void connection_get_info(const struct Connection* connection, struct ConnectionInfo* info) {
    bool can_write = connection->state == CONNECTION_OPEN && !connection->is_ending;

    *info = (struct ConnectionInfo) {
        .state = connection->state,
        .problem = connection->problem,
        .waiting = get_waiting(connection),
        .room = can_write ? CONNECTION_ROOM - (connection->send_end - connection->confirmed) : 0,
        .is_ended = connection->is_ended || connection->state == CONNECTION_LOST,
        .was_ended = connection->is_ended,
        .is_ending = connection->is_ending,
        .is_delivered = connection->confirmed == get_last(connection),
        .has_visitor = connection->state == CONNECTION_LISTENING && find_visitor(connection) != NULL,
        // all of these only grow
        .news = connection->receive_next + connection->confirmed + connection->state + connection->is_ended + connection->num_visitors,
        .our_address = connection->our_address,
        .their_address = connection->their_address,
        .our_port = connection->our_port,
        .their_port = connection->their_port,
    };
}

uint32_t connection_peek(const struct Connection* connection, uint8_t* data, uint32_t size) {
    uint32_t length = smallest(size, get_waiting(connection));

    if (length > 0) {
        copy_out(connection->incoming, connection->read_next, data, length);
    }
    return length;
}

uint32_t connection_read(struct Connection* connection, uint8_t* data, uint32_t size) {
    uint32_t length = connection_peek(connection, data, size);

    connection->read_next += length;
    // tell them when there is a lot more room again
    uint32_t window_end = connection->receive_next + get_window(connection);
    if (length > 0 && distance(connection->window_end, window_end) >= MAX_WINDOW / 2 && connection->confirms_wanted == 0) {
        connection->confirms_wanted = 1;
    }
    return length;
}

uint32_t connection_write(struct Connection* connection, const uint8_t* data, uint32_t size) {
    struct ConnectionInfo info;

    connection_get_info(connection, &info);
    uint32_t length = smallest(size, info.room);
    if (length > 0) {
        copy_in(connection->outgoing, connection->send_end, data, length);
        connection->send_end += length;
    }
    return length;
}

void connection_end(struct Connection* connection) {
    connection->is_ending = true;
}

void connection_cut(struct Connection* connection) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        if (connections[i] != NULL && connections[i]->listener == connection) {
            connection_cut(connections[i]);
        }
    }
    if (connection->state == CONNECTION_OPEN) {
        send_packet(connection, FLAG_RESET | FLAG_CONFIRM, connection->send_next, 0);
    }
    remove(connection);
}

void connection_close(struct Connection* connection) {
    // they must know if something they sent was never read
    if (connection->state != CONNECTION_OPEN || get_waiting(connection) > 0) {
        connection_cut(connection);
        return;
    }
    connection_end(connection);
    connection->is_left = true;
    connection->left_until = timer_ms() + END_TIME;
    if (connection->is_ended && connection->confirmed == get_last(connection)) {
        connection->left_until = timer_ms() + KEEP_TIME;
    }
}
