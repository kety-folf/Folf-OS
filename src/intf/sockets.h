#pragma once

#include "net.h"

#include <stdbool.h>
#include <stdint.h>

// A socket is one end of a conversation: with another computer, or between two
// programs here. Programs use them as streams (see streams.h), so they can read and
// write them like files. Our own calls and those of Linux programs are both made
// from this.

#define SOCKET_NAME_SIZE 108
#define SOCKET_MOST_VISITORS 16

enum SocketKind {
    SOCKET_CONNECTION, // over the network (TCP)
    SOCKET_PACKETS, // the same, but single packets (UDP)
    SOCKET_LOCAL, // between programs, with names instead of addresses
};

struct SocketAddress {
    struct NetAddress address; // or none
    uint16_t port;
    uint16_t name_length; // for local ones. 0 if it has no name.
    char name[SOCKET_NAME_SIZE]; // can contain any byte
};

// What can go wrong, besides the results in streams.h. A problem of the network is
// SOCKET_NET_PROBLEM minus its number in net.h.
#define SOCKET_NO_MEMORY -110
#define SOCKET_NAME_TAKEN -111 // or the port
#define SOCKET_NOT_CONNECTED -112
#define SOCKET_IS_CONNECTED -113
#define SOCKET_WRONG_KIND -114
#define SOCKET_BAD_ADDRESS -115 // that isn't an address of this computer
#define SOCKET_NOBODY -116 // no program has this name
#define SOCKET_TOO_LONG -117 // for one packet
#define SOCKET_BUSY -118 // it is connecting already
#define SOCKET_STARTED -119 // now it is connecting
#define SOCKET_OTHER_TYPE -120 // that one sends bytes and this one messages, or the other way
#define SOCKET_NET_PROBLEM -130

struct Socket; // see sockets.c
struct Gift; // see streams.h

struct Socket* socket_make(enum SocketKind kind); // NULL if there is no memory
bool socket_make_pair(struct Socket* pair[2], bool has_messages); // two local ones that are connected

// A local one sends bytes, like a pipe, unless this is called right after it was made. Then
// everything that is written at once is also read at once.
void socket_use_messages(struct Socket* socket);
bool socket_has_messages(const struct Socket* socket); // also true for packets
void socket_close(struct Socket* socket);

enum SocketKind socket_kind(const struct Socket* socket);

// Use only NET_IP4 or NET_IP6, instead of both.
void socket_set_families(struct Socket* socket, uint8_t families);
uint8_t socket_families(const struct Socket* socket);

// Choose its address or name. Port 0 is any that is free.
int64_t socket_name(struct Socket* socket, const struct SocketAddress* address);

// Let others connect to it. Room is for those that aren't accepted yet.
int64_t socket_listen(struct Socket* socket, int room);
bool socket_is_listening(const struct Socket* socket);
int64_t socket_accept(struct Socket* socket, struct Socket** visitor, bool can_wait);

// Without waiting, the result is SOCKET_STARTED. Then it can be written to once it is
// connected, and socket_take_problem() says if that worked.
int64_t socket_connect(struct Socket* socket, const struct SocketAddress* address, bool can_wait);
void socket_disconnect(struct Socket* socket); // only for packets

// Read what there is. 0 is the end, or an empty packet. from can be NULL, or else it
// gets who sent the packet. If the packet was longer, whole_size says so.
struct SocketRead {
    bool can_wait;
    bool is_peek; // leave it there
    struct SocketAddress* from;
    uint64_t whole_size;

    // Only local ones have gifts. Without takes_gift they are thrown away.
    bool takes_gift;
    struct Gift* gift; // or NULL
    uint64_t left; // more bytes that belong to it
};
int64_t socket_read(struct Socket* socket, uint8_t* data, uint64_t size, struct SocketRead* how);

// Write everything. to is only for packets, and NULL if it is connected.
int64_t socket_write(struct Socket* socket, const uint8_t* data, uint64_t size, const struct SocketAddress* to, bool can_wait);

// The same for a local one, with something else. If the result is above 0, the socket has it. With
// messages, 0 is enough.
int64_t socket_write_gift(struct Socket* socket, const uint8_t* data, uint64_t size, struct Gift* gift, bool can_wait);

// Will this one, or one that is on its way to it, read what the other one writes? is_inside
// must ask the same for what is in a gift.
bool socket_gets(const struct Socket* socket, const struct Socket* writer, bool (*is_inside)(const struct Gift* gift, const struct Socket* writer));

// Who uses a local one, for the other side. 0 if it isn't known.
struct SocketOwner {
    int32_t program;
    int32_t user;
    int32_t group;
};
void socket_set_owner(struct Socket* socket, struct SocketOwner owner);
void socket_set_their_owner(struct Socket* socket, struct SocketOwner owner); // only needed for a pair
struct SocketOwner socket_their_owner(const struct Socket* socket);

// Stop reading or writing. The other side notices.
int64_t socket_end(struct Socket* socket, bool reading, bool writing);

// False if it has none.
bool socket_get_address(const struct Socket* socket, bool is_theirs, struct SocketAddress* address);

// What went wrong since this was last asked, or 0
int64_t socket_take_problem(struct Socket* socket);

struct SocketState {
    bool can_read; // also if the result would be a problem or the end
    bool can_write;
    bool is_ended; // the other side won't write any more
    bool is_cut; // in both directions
    bool has_problem;
    uint32_t waiting; // bytes
};
void socket_get_state(const struct Socket* socket, struct SocketState* state);
uint64_t socket_news(const struct Socket* socket); // as in streams.h

// How many ms to wait at most, or 0 for no limit
void socket_set_limits(struct Socket* socket, const uint32_t* reading, const uint32_t* writing);
void socket_get_limits(const struct Socket* socket, uint32_t* reading, uint32_t* writing);

// Does a program use this name?
bool socket_has_name(const char* name, uint32_t length);

// Nobody can find the program with this name any more. False if there is none.
bool socket_forget_name(const char* name, uint32_t length);

// Get an address for this computer if it has none yet, so that others can be reached.
int64_t socket_prepare();

// Find another computer by its name. See net_find_addresses.
int64_t socket_find(const char* name, struct NetAddress addresses[NET_MOST_ADDRESSES], int* count);
