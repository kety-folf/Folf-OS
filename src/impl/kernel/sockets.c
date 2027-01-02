#include "sockets.h"
#include "connections.h"
#include "memory.h"
#include "net.h"
#include "net_user.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "udp.h"

#include <stddef.h>

// Other tasks can use the same socket while one waits here. So after waiting,
// everything must be looked at again.

#define ROOM_TO_WRITE 2048 // don't wake up a program for less

struct Socket {
    enum SocketKind kind;
    uint8_t families;
    struct SocketAddress ours;
    struct SocketAddress theirs; // of packets and local ones
    uint32_t read_limit;
    uint32_t write_limit;
    bool is_read_ended; // this program doesn't want more

    struct Connection* connection; // or NULL
    bool is_problem_known;

    struct UdpPort* port; // or NULL

    // A local one that is connected has two pipes.
    bool is_connected;
    bool has_messages;
    struct Stream* input; // NULL if that direction has ended
    struct Stream* output;
    struct SocketOwner owner;
    struct SocketOwner their_owner;

    bool is_listening;
    int room;
    int num_visitors; // that weren't accepted yet, only for local ones
    struct Socket* visitors[SOCKET_MOST_VISITORS];
    uint32_t visitors_ever;
    uint64_t news; // of what it had before, see socket_news
    struct Socket* next_named; // in the list of local ones with a name
};

static struct Socket* first_named = NULL;

static int64_t net_problem(enum NetResult result) {
    return result == NET_OK ? 0 : result == NET_STOPPED ? STREAM_INTERRUPTED : SOCKET_NET_PROBLEM - (int64_t) result;
}

// Wait a moment. Returns why there should be no more waiting, or 0.
static int64_t rest(uint64_t start, uint32_t limit, bool can_wait) {
    if (!can_wait || (limit != 0 && timer_ms() - start >= limit)) {
        return STREAM_MUST_WAIT;
    }
    if (tasks_is_interrupted()) {
        return STREAM_INTERRUPTED;
    }
    timer_rest();
    return 0;
}

// ---- Using the network ----

// Only one task can ask the network for something at a time.
static int64_t take_network() {
    while (!net_take()) {
        if (tasks_is_interrupted()) {
            return STREAM_INTERRUPTED;
        }
        timer_rest();
    }
    net_set_stop(tasks_is_interrupted);
    return 0;
}

static void release_network() {
    net_set_stop(NULL);
    net_release();
}

// Get an address for this computer, if it is needed.
static int64_t prepare(struct NetAddress other) {
    if (net_is_prepared(other)) {
        return 0;
    }

    int64_t problem = take_network();
    if (problem == 0) {
        problem = net_problem(net_prepare(other));
        release_network();
    }
    return problem;
}

int64_t socket_prepare() {
    return prepare(net_v4(0));
}

int64_t socket_find(const char* name, struct NetAddress addresses[NET_MOST_ADDRESSES], int* count) {
    struct NetAddress address;
    bool is_easy = strcmp(name, "localhost") == 0 || net_read_address(name, &address);
    int64_t problem = is_easy ? 0 : socket_prepare();

    if (problem == 0) {
        problem = take_network();
    }
    if (problem == 0) {
        problem = net_problem(net_find_addresses(name, addresses, count));
        release_network();
    }
    return problem;
}

// ---- Making and closing ----

struct Socket* socket_make(enum SocketKind kind) {
    struct Socket* socket = memory_alloc(sizeof(*socket));

    if (socket != NULL) {
        memset(socket, 0, sizeof(*socket));
        socket->kind = kind;
        socket->families = NET_BOTH;
    }
    return socket;
}

enum SocketKind socket_kind(const struct Socket* socket) {
    return socket->kind;
}

void socket_use_messages(struct Socket* socket) {
    socket->has_messages = true;
}

bool socket_has_messages(const struct Socket* socket) {
    return socket->kind == SOCKET_PACKETS || socket->has_messages;
}

void socket_set_families(struct Socket* socket, uint8_t families) {
    socket->families = families;
}

uint8_t socket_families(const struct Socket* socket) {
    return socket->families;
}

static bool join(struct Socket* one, struct Socket* other) {
    struct Stream* streams[4];

    if (!stream_make_pipe(&streams[0], &streams[1])) {
        return false;
    }
    if (!stream_make_pipe(&streams[2], &streams[3])) {
        stream_release(streams[0]);
        stream_release(streams[1]);
        return false;
    }
    one->input = streams[0];
    other->output = streams[1];
    other->input = streams[2];
    one->output = streams[3];
    one->their_owner = other->owner;
    other->their_owner = one->owner;
    other->has_messages = one->has_messages;
    one->is_connected = true;
    other->is_connected = true;
    return true;
}

bool socket_make_pair(struct Socket* pair[2], bool has_messages) {
    pair[0] = socket_make(SOCKET_LOCAL);
    pair[1] = socket_make(SOCKET_LOCAL);
    if (pair[0] != NULL) {
        pair[0]->has_messages = has_messages;
    }
    if (pair[0] != NULL && pair[1] != NULL && join(pair[0], pair[1])) {
        return true;
    }
    memory_free(pair[0]);
    memory_free(pair[1]);
    return false;
}

static void forget_named(struct Socket* socket) {
    for (struct Socket** place = &first_named; *place != NULL; place = &(*place)->next_named) {
        if (*place == socket) {
            *place = socket->next_named;
            return;
        }
    }
}

void socket_close(struct Socket* socket) {
    forget_named(socket);
    for (int i = 0; i < socket->num_visitors; i++) {
        socket_close(socket->visitors[i]);
    }
    stream_release(socket->input);
    stream_release(socket->output);
    if (socket->connection != NULL) {
        connection_close(socket->connection);
    }
    if (socket->port != NULL) {
        udp_port_close(socket->port);
        memory_free(socket->port);
    }
    memory_free(socket);
}

// ---- Names ----

static struct Socket* find_named(const char* name, uint32_t length) {
    for (struct Socket* socket = first_named; socket != NULL; socket = socket->next_named) {
        if (socket->ours.name_length == length && memcmp(socket->ours.name, name, length) == 0) {
            return socket;
        }
    }

    return NULL;
}

bool socket_has_name(const char* name, uint32_t length) {
    return find_named(name, length) != NULL;
}

bool socket_forget_name(const char* name, uint32_t length) {
    struct Socket* socket = find_named(name, length);

    if (socket != NULL) {
        forget_named(socket); // it still knows its name, like on Unix
    }
    return socket != NULL;
}

static int64_t open_port(struct Socket* socket, struct NetAddress address, uint16_t number) {
    struct UdpPort* port = memory_alloc(sizeof(*port));

    if (port == NULL) {
        return SOCKET_NO_MEMORY;
    }
    memset(port, 0, sizeof(*port));
    port->our_address = address;
    port->families = net_is_none(address) ? socket->families : net_kind(address);
    port->our_port = number;
    if (!udp_port_open(port)) {
        memory_free(port);
        return SOCKET_NAME_TAKEN;
    }
    socket->port = port;
    socket->ours.address = address;
    socket->ours.port = port->our_port;
    return 0;
}

int64_t socket_name(struct Socket* socket, const struct SocketAddress* address) {
    if (socket->ours.port != 0 || socket->ours.name_length != 0 || socket->connection != NULL) {
        return SOCKET_IS_CONNECTED;
    }

    if (socket->kind == SOCKET_LOCAL) {
        if (find_named(address->name, address->name_length) != NULL) {
            return SOCKET_NAME_TAKEN;
        }
        socket->ours = *address;
        socket->next_named = first_named;
        first_named = socket;
        return 0;
    }

    bool is_any = net_is_none(address->address);
    uint8_t families = is_any ? socket->families : net_kind(address->address);
    if (!is_any && (!net_is_here(address->address) || !(families & socket->families))) {
        return SOCKET_BAD_ADDRESS;
    }
    if (socket->kind == SOCKET_PACKETS) {
        return open_port(socket, address->address, address->port);
    }
    if (address->port != 0 && connection_is_port_used(address->port, families)) {
        return SOCKET_NAME_TAKEN;
    }
    socket->ours.address = address->address;
    socket->ours.port = address->port != 0 ? address->port : connection_choose_port();
    return 0;
}

bool socket_get_address(const struct Socket* socket, bool is_theirs, struct SocketAddress* address) {
    if (socket->kind != SOCKET_CONNECTION || socket->connection == NULL) {
        *address = is_theirs ? socket->theirs : socket->ours;
        return !is_theirs || (socket->kind == SOCKET_LOCAL ? socket->is_connected : socket->theirs.port != 0);
    }

    struct ConnectionInfo info;
    connection_get_info(socket->connection, &info);
    *address = (struct SocketAddress) {
        .address = is_theirs ? info.their_address : info.our_address,
        .port = is_theirs ? info.their_port : info.our_port,
    };
    return !is_theirs || info.state == CONNECTION_OPEN;
}

// ---- Listening ----

int64_t socket_listen(struct Socket* socket, int room) {
    room = room < 1 ? 1 : room > SOCKET_MOST_VISITORS ? SOCKET_MOST_VISITORS : room;
    if (socket->kind == SOCKET_PACKETS) {
        return SOCKET_WRONG_KIND;
    }
    if (socket->is_listening) {
        socket->room = room;
        return 0;
    }
    if (socket->connection != NULL || socket->is_connected || (socket->kind == SOCKET_LOCAL && socket->ours.name_length == 0)) {
        return SOCKET_NOT_CONNECTED;
    }

    if (socket->kind == SOCKET_CONNECTION) {
        // Others can only connect if this computer has an address. Programs here
        // can without one.
        int64_t problem = net_is_none(socket->ours.address) ? socket_prepare() : 0;
        if (problem == STREAM_INTERRUPTED) {
            return problem;
        }
        if (socket->connection != NULL) {
            return SOCKET_IS_CONNECTED; // another task was faster
        }
        uint8_t families = net_is_none(socket->ours.address) ? socket->families : net_kind(socket->ours.address);
        if (socket->ours.port != 0 && connection_is_port_used(socket->ours.port, families)) {
            return SOCKET_NAME_TAKEN;
        }
        socket->connection = connection_listen(socket->ours.address, families, socket->ours.port, room);
        if (socket->connection == NULL) {
            return SOCKET_NO_MEMORY;
        }
    }
    socket->room = room;
    socket->is_listening = true;
    return 0;
}

bool socket_is_listening(const struct Socket* socket) {
    return socket->is_listening;
}

static int64_t take_visitor(struct Socket* socket, struct Socket** visitor) {
    if (socket->kind == SOCKET_LOCAL) {
        if (socket->num_visitors == 0) {
            return STREAM_MUST_WAIT;
        }
        *visitor = socket->visitors[0];
        socket->num_visitors--;
        memmove(socket->visitors, socket->visitors + 1, socket->num_visitors * sizeof(socket->visitors[0]));
        return 0;
    }

    struct Socket* new = socket_make(SOCKET_CONNECTION);
    if (new == NULL) {
        return SOCKET_NO_MEMORY;
    }
    new->connection = connection_accept(socket->connection);
    new->families = socket->families;
    if (new->connection == NULL) {
        memory_free(new);
        return STREAM_MUST_WAIT;
    }
    *visitor = new;
    return 0;
}

int64_t socket_accept(struct Socket* socket, struct Socket** visitor, bool can_wait) {
    uint64_t start = timer_ms();

    if (!socket->is_listening) {
        return socket->kind == SOCKET_PACKETS ? SOCKET_WRONG_KIND : SOCKET_NOT_CONNECTED;
    }
    while (true) {
        net_poll();

        int64_t result = take_visitor(socket, visitor);
        if (result != STREAM_MUST_WAIT) {
            return result;
        }
        result = rest(start, socket->read_limit, can_wait);
        if (result != 0) {
            return result;
        }
    }
}

// ---- Connecting ----

static int64_t connect_local(struct Socket* socket, const struct SocketAddress* address, bool can_wait) {
    uint64_t start = timer_ms();

    while (true) {
        struct Socket* server = find_named(address->name, address->name_length);

        if (socket->is_connected || socket->is_listening) {
            return SOCKET_IS_CONNECTED;
        }
        if (server == NULL) {
            return SOCKET_NOBODY;
        }
        if (server->has_messages != socket->has_messages) {
            return SOCKET_OTHER_TYPE;
        }
        if (!server->is_listening) {
            return net_problem(NET_REFUSED);
        }
        if (server->num_visitors < server->room) {
            struct Socket* visitor = socket_make(SOCKET_LOCAL);

            if (visitor != NULL) {
                visitor->owner = server->owner;
            }
            if (visitor == NULL || !join(socket, visitor)) {
                memory_free(visitor);
                return SOCKET_NO_MEMORY;
            }
            visitor->ours = server->ours;
            visitor->theirs = socket->ours;
            socket->theirs = server->ours;
            server->visitors[server->num_visitors++] = visitor;
            server->visitors_ever++;
            return 0;
        }

        int64_t result = rest(start, socket->write_limit, can_wait);
        if (result != 0) {
            return result;
        }
    }
}

static int64_t connect_packets(struct Socket* socket, const struct SocketAddress* address) {
    int64_t problem = prepare(address->address);

    if (problem == 0 && socket->port == NULL) {
        problem = open_port(socket, net_v4(0), 0);
    }
    if (problem != 0) {
        return problem;
    }
    socket->theirs = *address;
    socket->ours.address = net_our_address(address->address);
    socket->port->their_address = address->address;
    socket->port->their_port = address->port;
    return 0;
}

void socket_disconnect(struct Socket* socket) {
    if (socket->kind == SOCKET_PACKETS && socket->port != NULL) {
        socket->theirs = (struct SocketAddress) { 0 };
        socket->ours.address = socket->port->our_address;
        socket->port->their_address = net_v4(0);
        socket->port->their_port = 0;
    }
}

// Returns SOCKET_BUSY if it isn't clear yet.
static int64_t finish_connecting(struct Socket* socket) {
    struct ConnectionInfo info;

    if (socket->connection == NULL) {
        return SOCKET_NOT_CONNECTED;
    }
    connection_get_info(socket->connection, &info);
    if (info.state != CONNECTION_LOST) {
        return info.state == CONNECTION_OPEN ? 0 : SOCKET_BUSY;
    }
    connection_close(socket->connection);
    socket->connection = NULL;
    return net_problem(info.problem);
}

static int64_t connect_connection(struct Socket* socket, const struct SocketAddress* address, bool can_wait) {
    uint64_t start = timer_ms();
    struct ConnectionInfo info = { 0 };

    // after one that didn't work, the program can try again
    if (socket->connection != NULL) {
        connection_get_info(socket->connection, &info);
    }
    if (info.state == CONNECTION_LOST && socket->is_problem_known) {
        connection_close(socket->connection);
        socket->connection = NULL;
    }

    if (socket->connection == NULL) {
        int64_t problem = address->port == 0 ? net_problem(NET_REFUSED) : prepare(address->address);

        if (problem != 0) {
            return problem;
        }
        if (socket->connection != NULL) {
            return SOCKET_BUSY;
        }
        socket->is_problem_known = false;
        socket->connection = connection_start(address->address, address->port, socket->ours.port);
        if (socket->connection == NULL) {
            return socket->ours.port != 0 ? SOCKET_NAME_TAKEN : SOCKET_NO_MEMORY;
        }
        net_poll();
        if (!can_wait) {
            return SOCKET_STARTED;
        }
    } else {
        int64_t result = socket->is_listening ? SOCKET_IS_CONNECTED : finish_connecting(socket);

        if (result != SOCKET_BUSY || !can_wait) {
            return result == 0 ? SOCKET_IS_CONNECTED : result;
        }
    }

    while (true) {
        net_poll();

        int64_t result = finish_connecting(socket);
        if (result != SOCKET_BUSY) {
            return result;
        }
        result = rest(start, socket->write_limit, true);
        if (result != 0) {
            return result == STREAM_MUST_WAIT ? SOCKET_STARTED : result; // it goes on
        }
    }
}

// Without an address, it is this computer.
static int64_t choose_address(const struct Socket* socket, struct NetAddress* address) {
    if (net_is_none(*address)) {
        *address = socket->families & NET_IP6 ? net_loop_address() : net_v4(NET_THIS_COMPUTER);
    }
    return net_kind(*address) & socket->families ? 0 : net_problem(NET_UNREACHABLE);
}

int64_t socket_connect(struct Socket* socket, const struct SocketAddress* address, bool can_wait) {
    struct SocketAddress to = *address;

    if (socket->kind != SOCKET_LOCAL) {
        int64_t problem = choose_address(socket, &to.address);
        if (problem != 0) {
            return problem;
        }
    }
    return socket->kind == SOCKET_LOCAL ? connect_local(socket, address, can_wait)
        : socket->kind == SOCKET_PACKETS ? connect_packets(socket, &to) : connect_connection(socket, &to, can_wait);
}

// ---- Reading ----

// What is wrong with a lost connection, but only once
static int64_t tell_problem(struct Socket* socket, const struct ConnectionInfo* info, int64_t later) {
    if (socket->is_problem_known) {
        return later;
    }
    socket->is_problem_known = true;
    // if it was done, it is no surprise that it doesn't want more
    return info->was_ended ? STREAM_NO_READER : net_problem(info->problem);
}

static int64_t read_connection(struct Socket* socket, uint8_t* data, uint64_t size, bool is_peek) {
    struct ConnectionInfo info;

    if (socket->connection == NULL || socket->is_listening) {
        return SOCKET_NOT_CONNECTED;
    }
    connection_get_info(socket->connection, &info);
    if (info.waiting > 0) {
        size = size < CONNECTION_ROOM ? size : CONNECTION_ROOM;
        return is_peek ? connection_peek(socket->connection, data, size) : connection_read(socket->connection, data, size);
    }
    if (socket->is_read_ended) {
        return 0;
    }
    if (info.state == CONNECTION_LOST && !info.was_ended) {
        return tell_problem(socket, &info, 0);
    }
    return info.is_ended ? 0 : STREAM_MUST_WAIT;
}

static int64_t read_packet(struct Socket* socket, uint8_t* data, uint64_t size, struct SocketRead* how) {
    const struct UdpPacket* packet = socket->port != NULL ? udp_port_first(socket->port) : NULL;

    if (packet == NULL) {
        return socket->is_read_ended ? 0 : STREAM_MUST_WAIT;
    }

    uint64_t length = size < packet->length ? size : packet->length;
    memcpy(data, packet->data, length);
    how->whole_size = packet->length;
    if (how->from != NULL) {
        *how->from = (struct SocketAddress) { .address = packet->from, .port = packet->from_port };
    }
    if (!how->is_peek) {
        udp_port_next(socket->port);
    }
    return length;
}

static int64_t read_local(struct Socket* socket, uint8_t* data, uint64_t size, struct SocketRead* how) {
    how->gift = NULL;
    how->left = 0;
    if (!socket->is_connected) {
        return SOCKET_WRONG_KIND;
    }
    if (socket->input == NULL) {
        return 0;
    }
    if (!stream_can_read(socket->input)) {
        return STREAM_MUST_WAIT; // even to read nothing
    }

    int64_t result = socket->has_messages ? stream_read_message(socket->input, data, size, how->is_peek, &how->gift, &how->whole_size)
        : stream_read_gift(socket->input, data, size, how->is_peek, &how->gift, &how->left);
    if (how->gift != NULL && !how->takes_gift) {
        if (!how->is_peek) {
            how->gift->forget(how->gift);
        }
        how->gift = NULL;
    }
    return result;
}

int64_t socket_read(struct Socket* socket, uint8_t* data, uint64_t size, struct SocketRead* how) {
    uint64_t start = timer_ms();

    while (true) {
        if (socket->kind != SOCKET_LOCAL) {
            net_poll();
        }

        int64_t result = socket->kind == SOCKET_LOCAL ? read_local(socket, data, size, how)
            : socket->kind == SOCKET_PACKETS ? read_packet(socket, data, size, how) : read_connection(socket, data, size, how->is_peek);
        if (result != STREAM_MUST_WAIT) {
            return result;
        }
        result = rest(start, socket->read_limit, how->can_wait);
        if (result != 0) {
            return result;
        }
    }
}

// ---- Writing ----

static int64_t write_connection(struct Socket* socket, const uint8_t* data, uint64_t size) {
    struct ConnectionInfo info;

    if (socket->connection == NULL || socket->is_listening) {
        return STREAM_NO_READER;
    }
    connection_get_info(socket->connection, &info);
    if (info.state == CONNECTION_LOST) {
        return tell_problem(socket, &info, STREAM_NO_READER);
    }
    if (info.is_ending) {
        return STREAM_NO_READER;
    }
    uint32_t done = connection_write(socket->connection, data, size < CONNECTION_ROOM ? size : CONNECTION_ROOM);
    net_poll();
    return done > 0 || size == 0 ? (int64_t) done : STREAM_MUST_WAIT;
}

static int64_t write_local(struct Socket* socket, const uint8_t* data, uint64_t size, struct Gift* gift) {
    if (!socket->is_connected) {
        return SOCKET_NOT_CONNECTED;
    }
    if (socket->output == NULL) {
        return STREAM_NO_READER;
    }
    if (socket->has_messages) {
        return stream_write_message(socket->output, data, size, gift);
    }

    int64_t result = stream_write(socket->output, data, size, false);
    if (result > 0 && gift != NULL) {
        stream_give(socket->output, gift, result);
    }
    return result;
}

static int64_t write_packet(struct Socket* socket, const uint8_t* data, uint64_t size, const struct SocketAddress* address) {
    struct SocketAddress to = address != NULL ? *address : socket->theirs;

    if (to.port == 0) {
        return address != NULL ? SOCKET_BAD_ADDRESS : SOCKET_NOT_CONNECTED;
    }
    int64_t problem = choose_address(socket, &to.address);
    if (size > (net_is_v4(to.address) ? UDP_MAX_DATA : UDP_MAX_DATA_IP6)) {
        return SOCKET_TOO_LONG;
    }
    if (problem == 0) {
        problem = prepare(to.address);
    }
    if (problem == 0 && socket->port == NULL) {
        problem = open_port(socket, net_v4(0), 0);
    }
    if (problem == 0) {
        problem = net_problem(udp_port_send(socket->port, to.address, to.port, data, size));
    }
    return problem == 0 ? (int64_t) size : problem;
}

static int64_t write(struct Socket* socket, const uint8_t* data, uint64_t size, const struct SocketAddress* to, struct Gift* gift, bool can_wait) {
    uint64_t start = timer_ms();
    uint64_t done = 0;

    if (socket->kind == SOCKET_PACKETS) {
        return write_packet(socket, data, size, to);
    }
    while (true) {
        int64_t result = socket->kind == SOCKET_LOCAL ? write_local(socket, data + done, size - done, done == 0 ? gift : NULL)
            : write_connection(socket, data + done, size - done);

        if (result >= 0) {
            done += result;
            if (done == size) {
                return done;
            }
            result = tasks_current()->is_stop_wanted ? STREAM_INTERRUPTED : 0;
            tasks_yield();
        } else if (result == STREAM_MUST_WAIT) {
            result = rest(start, socket->write_limit, can_wait);
            net_poll();
        }
        if (result != 0) {
            return done > 0 ? (int64_t) done : result;
        }
    }
}

int64_t socket_write(struct Socket* socket, const uint8_t* data, uint64_t size, const struct SocketAddress* to, bool can_wait) {
    return write(socket, data, size, to, NULL, can_wait);
}

int64_t socket_write_gift(struct Socket* socket, const uint8_t* data, uint64_t size, struct Gift* gift, bool can_wait) {
    return write(socket, data, size, NULL, gift, can_wait);
}

bool socket_gets(const struct Socket* socket, const struct Socket* writer, bool (*is_inside)(const struct Gift* gift, const struct Socket* writer)) {
    if (socket->input != NULL) {
        if (writer->output != NULL && writer->output->pipe == socket->input->pipe) {
            return true;
        }
        for (const struct Gift* gift = stream_first_gift(socket->input); gift != NULL; gift = gift->next) {
            if (is_inside(gift, writer)) {
                return true;
            }
        }
    }
    for (int i = 0; i < socket->num_visitors; i++) {
        if (socket_gets(socket->visitors[i], writer, is_inside)) {
            return true;
        }
    }
    return false;
}

void socket_set_owner(struct Socket* socket, struct SocketOwner owner) {
    socket->owner = owner;
}

void socket_set_their_owner(struct Socket* socket, struct SocketOwner owner) {
    socket->their_owner = owner;
}

struct SocketOwner socket_their_owner(const struct Socket* socket) {
    return socket->their_owner;
}

// ---- The rest ----

int64_t socket_end(struct Socket* socket, bool reading, bool writing) {
    struct SocketAddress theirs;

    if (socket->kind != SOCKET_LOCAL && !socket_get_address(socket, true, &theirs)) {
        return SOCKET_NOT_CONNECTED;
    }
    if (socket->connection != NULL) {
        struct ConnectionInfo info;

        connection_get_info(socket->connection, &info);
        if (info.is_ended && info.is_ending && info.is_delivered) {
            return SOCKET_NOT_CONNECTED; // both sides are done already
        }
    }
    uint64_t news = socket_news(socket);
    if (reading) {
        socket->is_read_ended = true;
        stream_release(socket->input);
        socket->input = NULL;
    }
    if (writing) {
        stream_release(socket->output);
        socket->output = NULL;
        if (socket->connection != NULL) {
            connection_end(socket->connection);
            net_poll();
        }
    }
    socket->news += news - socket_news(socket) + 1; // the same as before, and one more
    return 0;
}

int64_t socket_take_problem(struct Socket* socket) {
    struct ConnectionInfo info;

    if (socket->connection == NULL) {
        return 0;
    }
    connection_get_info(socket->connection, &info);
    return info.state == CONNECTION_LOST ? tell_problem(socket, &info, 0) : 0;
}

void socket_get_state(const struct Socket* socket, struct SocketState* state) {
    *state = (struct SocketState) { 0 };

    if (socket->kind == SOCKET_PACKETS) {
        const struct UdpPacket* packet = socket->port != NULL ? udp_port_first(socket->port) : NULL;

        state->waiting = packet != NULL ? packet->length : 0;
        state->can_read = packet != NULL || socket->is_read_ended;
        state->can_write = true;
        state->is_ended = socket->is_read_ended;
    } else if (socket->kind == SOCKET_LOCAL) {
        bool is_input_ended = socket->is_connected && (socket->input == NULL || stream_is_cut(socket->input));
        bool is_output_ended = socket->is_connected && (socket->output == NULL || stream_is_cut(socket->output));

        state->waiting = socket->input == NULL ? 0 : socket->has_messages ? stream_message_size(socket->input) : stream_waiting(socket->input);
        state->can_read = socket->num_visitors > 0 || (socket->input != NULL && stream_waiting(socket->input) > 0) || is_input_ended;
        state->can_write = !socket->is_listening && (socket->output == NULL || stream_can_write(socket->output));
        state->is_ended = is_input_ended;
        state->is_cut = (is_input_ended && is_output_ended) || (!socket->is_connected && !socket->is_listening);
    } else if (socket->connection == NULL) {
        state->can_write = true;
        state->is_cut = true;
    } else {
        struct ConnectionInfo info;

        connection_get_info(socket->connection, &info);
        bool is_lost = info.state == CONNECTION_LOST;
        state->waiting = info.waiting;
        state->has_problem = is_lost && !socket->is_problem_known;
        state->is_ended = info.is_ended || (socket->is_read_ended && !socket->is_listening);
        state->is_cut = is_lost || (state->is_ended && info.is_ending);
        state->can_read = info.has_visitor || info.waiting > 0 || state->is_ended;
        state->can_write = is_lost || info.is_ending || (info.state == CONNECTION_OPEN && info.room >= ROOM_TO_WRITE);
    }
}

uint64_t socket_news(const struct Socket* socket) {
    struct ConnectionInfo info = { 0 };

    if (socket->connection != NULL) {
        connection_get_info(socket->connection, &info);
    }
    return socket->news + info.news + (socket->connection != NULL) + (socket->port != NULL ? socket->port->arrived : 0) + socket->visitors_ever + socket->is_connected
        + (socket->input != NULL ? stream_news(socket->input) : 0) + (socket->output != NULL ? stream_news(socket->output) : 0);
}

void socket_set_limits(struct Socket* socket, const uint32_t* reading, const uint32_t* writing) {
    if (reading != NULL) {
        socket->read_limit = *reading;
    }
    if (writing != NULL) {
        socket->write_limit = *writing;
    }
}

void socket_get_limits(const struct Socket* socket, uint32_t* reading, uint32_t* writing) {
    *reading = socket->read_limit;
    *writing = socket->write_limit;
}
