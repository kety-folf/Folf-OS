#pragma once

#include "net.h"

#include <stdbool.h>
#include <stdint.h>

// TCP connections: they deliver everything, in order, even if the network loses
// packets. There can be many at once, and others can also connect to us.
//
// Nothing here waits. net_poll() does the work, so whoever waits for something must
// call that often. For one simple conversation, tcp.h is easier.

#define CONNECTION_ROOM 65536 // for what is on its way, in each direction
#define CONNECTION_MOST_VISITORS 16 // that were not accepted yet, for each listener

struct Connection; // see connections.c

// Start one. our_port is 0 for any. NULL if there is no memory or the port is used.
struct Connection* connection_start(struct NetAddress address, uint16_t port, uint16_t our_port);

// Let others connect to a port. If address is 127.0.0.1 or ::1, only programs here can.
// If it is none, all can that use one of the families (NET_IP4, NET_IP6 or both). A port of
// 0 is any.
struct Connection* connection_listen(struct NetAddress address, uint8_t families, uint16_t port, int room);

// Is someone listening on this port already? And get one that isn't used.
bool connection_is_port_used(uint16_t port, uint8_t families);
uint16_t connection_choose_port();

// Get the next visitor, or NULL if there is none yet.
struct Connection* connection_accept(struct Connection* listener);

enum ConnectionState {
    CONNECTION_STARTING,
    CONNECTION_OPEN,
    CONNECTION_LISTENING,
    CONNECTION_LOST, // or it never worked. See the problem.
};

struct ConnectionInfo {
    enum ConnectionState state;
    enum NetResult problem;
    uint32_t waiting; // bytes that can be read
    uint32_t room; // for writing
    bool is_ended; // the other side won't send more than what is waiting
    bool was_ended; // it said so itself, and the connection wasn't just lost
    bool is_ending; // we won't send more
    bool is_delivered; // everything we sent has arrived, also the end
    bool has_visitor;
    uint32_t news; // changes each time something arrives, or there is more room
    struct NetAddress our_address;
    struct NetAddress their_address;
    uint16_t our_port;
    uint16_t their_port;
};
void connection_get_info(const struct Connection* connection, struct ConnectionInfo* info);

// These return how much was done, which can be 0. Peeking leaves it there.
uint32_t connection_read(struct Connection* connection, uint8_t* data, uint32_t size);
uint32_t connection_peek(const struct Connection* connection, uint8_t* data, uint32_t size);
uint32_t connection_write(struct Connection* connection, const uint8_t* data, uint32_t size);

// Say that nothing more comes from us. Reading still works.
void connection_end(struct Connection* connection);

// Don't use it after these. The first one still delivers what was written. The
// second one tells the other side that something is wrong.
void connection_close(struct Connection* connection);
void connection_cut(struct Connection* connection);

// ---- Only for net.c ----

void connections_init(); // forget all
void connections_packet(struct NetAddress from, struct NetAddress to, const uint8_t* packet, uint32_t length);

// The start of a packet that we sent came back, because it can't get there.
void connections_unreachable(struct NetAddress from, struct NetAddress to, const uint8_t packet[8]);
void connections_work(); // send what has to be sent now
