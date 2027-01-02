#include "linux_calls.h"
#include "bytes.h"
#include "memory.h"
#include "net.h"
#include "sockets.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"
#include "x11.h"

#include <stddef.h>

// Sockets, as Linux programs know them. What they do is in sockets.c.
//
// Over local ones, programs can also send open files to each other.

#define FAMILY_NONE 0
#define FAMILY_LOCAL 1
#define FAMILY_INTERNET 2
#define FAMILY_IP6 10

#define TYPE_MASK 0xF // the rest are flags, the same as for files
#define TYPE_CONNECTION 1
#define TYPE_PACKETS 2
#define TYPE_RAW 3
#define TYPE_MESSAGES 5 // like a connection, but each message stays in one piece
#define FLAG_BOTH 2 // for reading and writing
#define FLAG_DONT_WAIT 04000
#define FLAG_CLOSE_ON_START 02000000

// For sending and receiving
#define NOW_URGENT 0x1
#define NOW_PEEK 0x2
#define NOW_WHOLE_SIZE 0x20
#define NOW_DONT_WAIT 0x40
#define NOW_ALL 0x100
#define NOW_NO_SIGNAL 0x4000

#define GET_CLOSE_ON_START 0x40000000 // files that come along
#define EXTRA_IS_CUT 0x8 // in the answer

#define MAX_LIST 1024
#define MAX_PACKETS 1024
#define LOCAL_START 2 // where the name starts in the address
#define MAX_ADDRESS 128

struct InternetAddress {
    uint16_t family;
    uint8_t port[2]; // the big part first
    uint8_t address[4];
    uint8_t unused[8];
};

struct Ip6Address {
    uint16_t family;
    uint8_t port[2];
    uint32_t flow;
    uint8_t address[16];
    uint32_t card; // for addresses that only work in one network
};

#define CARD_NUMBER 2 // the first one is for this computer itself

struct ListItem {
    uint64_t address;
    uint64_t size;
};

struct Message {
    uint64_t address;
    uint32_t address_size;
    uint64_t list;
    uint64_t count;
    uint64_t extra;
    uint64_t extra_size;
    int32_t flags;
};

// What comes before each thing that is sent along
struct ExtraStart {
    uint64_t size; // with this
    int32_t level;
    int32_t type;
};

#define EXTRA_LEVEL 1
#define EXTRA_FILES 1
#define EXTRA_OWNER 2 // who sends it
#define MOST_FILES 253 // in one message
#define MOST_FILES_SENT 1024 // that nobody got yet
#define WHOLE_SIZE 32768 // what can come with files, at most. A message can be longer.

struct FileGift {
    struct Gift gift;
    int count;
    struct LinuxFile* files[MOST_FILES];
};

static int num_sent = 0; // of MOST_FILES_SENT

struct MessageOfMany {
    struct Message message;
    uint32_t done;
};

static int get_family(const struct Socket* socket) {
    return socket_kind(socket) == SOCKET_LOCAL ? FAMILY_LOCAL : socket_families(socket) == NET_IP4 ? FAMILY_INTERNET : FAMILY_IP6;
}

// Returns what is wrong, or 0.
static int64_t get_socket(uint64_t number, struct Socket** socket) {
    const struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (file->stream == NULL || file->stream->kind != STREAM_SOCKET) {
        return LINUX_NOT_A_SOCKET;
    }
    *socket = file->stream->socket;
    return 0;
}

static bool can_wait(uint64_t number, int flags) {
    return !(linux_get_file(number)->flags & FLAG_DONT_WAIT) && !(flags & NOW_DONT_WAIT);
}

// ---- Addresses ----

// The folder is added to a name without one, and otherwise it must always be written the
// same way.
bool linux_find_socket_name(const char* text, struct SocketAddress* address) {
    const char* folder = text[0] == '/' ? "" : location_current()->path;
    size_t length = strlen(folder);
    bool needs_slash = length > 0 && folder[length - 1] != '/';
    size_t total = length + needs_slash + strlen(text);

    if (total > SOCKET_NAME_SIZE) {
        return false;
    }
    *address = (struct SocketAddress) { .name_length = total };
    memcpy(address->name, folder, length);
    if (needs_slash) {
        address->name[length++] = '/';
    }
    memcpy(address->name + length, text, total - length);
    return true;
}

static int64_t read_address(uint64_t from, uint64_t size, const struct Socket* socket, struct SocketAddress* address) {
    uint8_t data[MAX_ADDRESS + 1] = { 0 }; // text in it always ends
    uint16_t family;

    if (size < sizeof(family) || size > MAX_ADDRESS) {
        return LINUX_BAD_VALUE;
    }
    if (!user_memory_check(from, size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(data, (const void*) from, size);
    memcpy(&family, data, sizeof(family));

    if (socket_kind(socket) == SOCKET_LOCAL) {
        const char* name = (const char*) data + LOCAL_START;

        size -= LOCAL_START;
        if (family != FAMILY_LOCAL || size == 0 || size > SOCKET_NAME_SIZE) {
            return LINUX_BAD_VALUE;
        }
        if (name[0] != '\0') {
            return linux_find_socket_name(name, address) ? 0 : LINUX_NAME_TOO_LONG;
        }
        *address = (struct SocketAddress) { .name_length = size };
        memcpy(address->name, name, size);
        return 0;
    }

    if (family != get_family(socket)) {
        return LINUX_WRONG_FAMILY;
    }
    if (size < (family == FAMILY_IP6 ? offsetof(struct Ip6Address, card) : sizeof(struct InternetAddress))) {
        return LINUX_BAD_VALUE;
    }
    // the port is at the same place in both
    *address = (struct SocketAddress) { .port = data[2] << 8 | data[3] };
    if (family == FAMILY_IP6) {
        memcpy(address->address.bytes, data + offsetof(struct Ip6Address, address), sizeof(address->address.bytes));
        if (net_is_v4(address->address) && net_v4_number(address->address) == 0) {
            address->address = net_v4(0);
        }
    } else {
        address->address = net_v4(get32(data + offsetof(struct InternetAddress, address)));
    }
    return 0;
}

// Give as much of an address as fits. Returns its whole size, or a problem.
static int64_t write_address(uint64_t to, uint32_t room, const struct Socket* socket, const struct SocketAddress* address) {
    uint8_t data[MAX_ADDRESS] = { 0 };
    uint16_t family = get_family(socket);
    uint32_t size;

    if (family == FAMILY_LOCAL) {
        size = LOCAL_START + address->name_length + (address->name_length > 0 && address->name[0] != '\0' ? 1 : 0);
        memcpy(data + LOCAL_START, address->name, address->name_length);
    } else {
        set16(data + 2, address->port);
        if (family == FAMILY_IP6) {
            uint32_t card = net_is_link_local(address->address) ? CARD_NUMBER : 0;

            size = sizeof(struct Ip6Address);
            memcpy(data + offsetof(struct Ip6Address, address), address->address.bytes, sizeof(address->address.bytes));
            memcpy(data + offsetof(struct Ip6Address, card), &card, sizeof(card));
        } else {
            size = sizeof(struct InternetAddress);
            set32(data + offsetof(struct InternetAddress, address), net_v4_number(address->address));
        }
    }
    memcpy(data, &family, sizeof(family));

    uint32_t length = size < room ? size : room;
    if (!user_memory_check(to, length, true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) to, data, length);
    return size;
}

// The same, but how much fits is in the program's memory, and is replaced. Without an
// address there, this does nothing.
static int64_t give_address(uint64_t to, uint64_t size_address, const struct Socket* socket, const struct SocketAddress* address) {
    int32_t size;

    if (to == 0) {
        return 0;
    }
    if (!user_memory_check(size_address, sizeof(size), true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&size, (const void*) size_address, sizeof(size));
    if (size < 0) {
        return LINUX_BAD_VALUE;
    }

    int64_t result = address == NULL ? 0 : write_address(to, size, socket, address);
    if (result < 0) {
        return result;
    }
    size = result;
    memcpy((void*) size_address, &size, sizeof(size));
    return 0;
}

// ---- Making and connecting ----

static int64_t get_kind(int family, int type, int protocol, enum SocketKind* kind) {
    if (family != FAMILY_LOCAL && family != FAMILY_INTERNET && family != FAMILY_IP6) {
        return LINUX_NO_FAMILY;
    }
    if (type & ~(TYPE_MASK | FLAG_DONT_WAIT | FLAG_CLOSE_ON_START)) {
        return LINUX_BAD_VALUE;
    }

    type &= TYPE_MASK;
    if (family != FAMILY_LOCAL && type == TYPE_RAW) {
        return LINUX_NOT_PERMITTED;
    }
    if (type != TYPE_CONNECTION && type != (family == FAMILY_LOCAL ? TYPE_MESSAGES : TYPE_PACKETS)) {
        return LINUX_NO_SUCH_TYPE;
    }
    if (protocol != 0 && protocol != (family == FAMILY_LOCAL ? FAMILY_LOCAL : type == TYPE_CONNECTION ? PROTOCOL_TCP : PROTOCOL_UDP)) {
        return LINUX_NO_PROTOCOL;
    }
    *kind = family == FAMILY_LOCAL ? SOCKET_LOCAL : type == TYPE_CONNECTION ? SOCKET_CONNECTION : SOCKET_PACKETS;
    return 0;
}

static struct SocketOwner get_owner() {
    return (struct SocketOwner) { tasks_number(tasks_program(tasks_current())), linux_get_user(), linux_get_user() };
}

int64_t linux_make_socket(int family, int type, int protocol) {
    enum SocketKind kind;
    int64_t problem = get_kind(family, type, protocol, &kind);

    if (problem != 0) {
        return problem;
    }
    struct Socket* socket = socket_make(kind);
    if (socket == NULL) {
        return LINUX_NO_MEMORY;
    }
    socket_set_families(socket, family == FAMILY_IP6 ? NET_BOTH : NET_IP4);
    if (kind == SOCKET_LOCAL && (type & TYPE_MASK) == TYPE_MESSAGES) {
        socket_use_messages(socket);
    }
    return linux_add_socket(socket, FLAG_BOTH | (type & ~TYPE_MASK));
}

int64_t linux_make_socket_pair(int family, int type, int protocol, uint64_t address) {
    enum SocketKind kind;
    struct Socket* pair[2];
    int32_t numbers[2];
    int flags = FLAG_BOTH | (type & ~TYPE_MASK);

    // these two are the same for a pair, except that the end can't be seen with the first one
    if (family == FAMILY_LOCAL && (type & TYPE_MASK) == TYPE_PACKETS) {
        type = (type & ~TYPE_MASK) | TYPE_MESSAGES;
    }
    int64_t problem = get_kind(family, type, protocol, &kind);

    if (problem != 0 || kind != SOCKET_LOCAL) {
        return problem != 0 ? problem : LINUX_NOT_SUPPORTED;
    }
    if (!user_memory_check(address, sizeof(numbers), true)) {
        return LINUX_BAD_ADDRESS;
    }
    if (!socket_make_pair(pair, (type & TYPE_MASK) == TYPE_MESSAGES)) {
        return LINUX_NO_MEMORY;
    }
    socket_set_their_owner(pair[0], get_owner());
    socket_set_their_owner(pair[1], get_owner());
    numbers[0] = linux_add_socket(pair[0], flags);
    if (numbers[0] < 0) {
        socket_close(pair[1]);
        return numbers[0];
    }
    numbers[1] = linux_add_socket(pair[1], flags);
    if (numbers[1] < 0) {
        linux_close(numbers[0]);
        return numbers[1];
    }
    memcpy((void*) address, numbers, sizeof(numbers));
    return 0;
}

// For these, Linux has only one answer if it is too late or too early.
static int64_t translate_order(int64_t result) {
    return result == SOCKET_NOT_CONNECTED || result == SOCKET_IS_CONNECTED ? LINUX_BAD_VALUE : linux_stream_result(result, false);
}

int64_t linux_name_socket(uint64_t number, uint64_t address, uint64_t size) {
    struct Socket* socket;
    struct SocketAddress name;
    int64_t problem = get_socket(number, &socket);

    if (problem == 0) {
        problem = read_address(address, size, socket, &name);
    }
    if (problem == 0 && socket_kind(socket) == SOCKET_LOCAL && !x11_is_allowed() && x11_is_server(&name)) {
        return LINUX_NAME_TAKEN;
    }
    return problem != 0 ? problem : translate_order(socket_name(socket, &name));
}

int64_t linux_listen(uint64_t number, int room) {
    struct Socket* socket;
    int64_t problem = get_socket(number, &socket);

    if (problem != 0) {
        return problem;
    }
    socket_set_owner(socket, get_owner());
    return translate_order(socket_listen(socket, room));
}

int64_t linux_accept(uint64_t number, uint64_t address, uint64_t size_address, int flags) {
    struct Socket* socket;
    struct Socket* visitor;
    struct SocketAddress theirs;
    int64_t result = get_socket(number, &socket);

    if (result == 0 && (flags & ~(FLAG_DONT_WAIT | FLAG_CLOSE_ON_START))) {
        result = LINUX_BAD_VALUE;
    }
    if (result == 0) {
        result = translate_order(socket_accept(socket, &visitor, can_wait(number, 0)));
    }
    if (result != 0) {
        return result;
    }

    socket_get_address(visitor, true, &theirs);
    result = give_address(address, size_address, visitor, &theirs);
    if (result != 0) {
        socket_close(visitor);
        return result;
    }
    return linux_add_socket(visitor, FLAG_BOTH | flags);
}

#define X11_TIME 5000 // ms to start it

// The first program with a window has to wait until there is a server for it.
static int64_t connect_x11(struct Socket* socket, const struct SocketAddress* to, bool can_wait) {
    uint64_t start = timer_ms();
    int64_t result = x11_is_allowed() ? socket_connect(socket, to, can_wait) : SOCKET_NOBODY;

    while (result == SOCKET_NOBODY && timer_ms() - start < X11_TIME && !tasks_is_interrupted() && x11_want()) {
        timer_rest();
        result = socket_connect(socket, to, can_wait);
    }
    return result;
}

int64_t linux_connect(uint64_t number, uint64_t address, uint64_t size) {
    struct Socket* socket;
    struct SocketAddress to;
    uint16_t family;
    int64_t result = get_socket(number, &socket);

    if (result != 0) {
        return result;
    }
    if (size >= sizeof(family) && user_memory_check(address, sizeof(family), false) && socket_kind(socket) == SOCKET_PACKETS) {
        memcpy(&family, (const void*) address, sizeof(family));
        if (family == FAMILY_NONE) {
            socket_disconnect(socket);
            return 0;
        }
    }

    result = read_address(address, size, socket, &to);
    if (result != 0) {
        return result;
    }
    socket_set_owner(socket, get_owner());
    if (socket_kind(socket) == SOCKET_LOCAL && x11_is_server(&to)) {
        result = connect_x11(socket, &to, can_wait(number, 0));
    } else {
        result = socket_connect(socket, &to, can_wait(number, 0));
    }
    if (result == SOCKET_NOBODY && to.name[0] == '\0') {
        return LINUX_REFUSED; // there is no file that could be missing
    }
    return linux_stream_result(result, false);
}

int64_t linux_end_socket(uint64_t number, int how) {
    struct Socket* socket;
    int64_t problem = get_socket(number, &socket);

    if (problem != 0) {
        return problem;
    }
    return how < 0 || how > 2 ? LINUX_BAD_VALUE : linux_stream_result(socket_end(socket, how != 1, how != 0), false);
}

int64_t linux_get_socket_address(uint64_t number, uint64_t address, uint64_t size_address, bool is_theirs) {
    struct Socket* socket;
    struct SocketAddress found;
    int64_t problem = get_socket(number, &socket);

    if (problem != 0) {
        return problem;
    }
    if (!socket_get_address(socket, is_theirs, &found)) {
        return LINUX_NOT_CONNECTED;
    }
    return address == 0 ? LINUX_BAD_ADDRESS : give_address(address, size_address, socket, &found);
}

// ---- Sending and receiving ----

static int64_t send(uint64_t number, struct Socket* socket, const void* data, uint64_t size, const struct SocketAddress* to, int flags) {
    if (flags & NOW_URGENT) {
        return LINUX_NOT_SUPPORTED;
    }

    int64_t result = socket_write(socket, data, size, to, can_wait(number, flags));
    if (result == SOCKET_NOT_CONNECTED && socket_kind(socket) == SOCKET_PACKETS) {
        return LINUX_NO_RECEIVER;
    }
    return linux_stream_result(result, !(flags & NOW_NO_SIGNAL));
}

int64_t linux_send(uint64_t number, uint64_t data, uint64_t size, int flags, uint64_t address, uint64_t address_size) {
    struct Socket* socket;
    struct SocketAddress to;
    int64_t problem = get_socket(number, &socket);

    if (problem != 0) {
        return problem;
    }
    if (!user_memory_check(data, size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    bool has_address = address != 0 && socket_kind(socket) == SOCKET_PACKETS;
    if (has_address) {
        problem = read_address(address, address_size, socket, &to);
        if (problem != 0) {
            return problem;
        }
    }
    return send(number, socket, (const void*) data, size, has_address ? &to : NULL, flags);
}

// from and the gift in how are for who calls this. The result can be more than size for a
// packet that was cut off, but only if the program asked for that.
static int64_t receive(uint64_t number, struct Socket* socket, uint8_t* data, uint64_t size, int flags, struct SocketRead* how, bool* is_cut) {
    bool is_packet = socket_has_messages(socket);
    uint64_t total = 0;
    int64_t result;

    if (flags & NOW_URGENT) {
        return LINUX_BAD_VALUE;
    }
    how->can_wait = can_wait(number, flags);
    how->is_peek = flags & NOW_PEEK;
    do {
        result = socket_read(socket, data + total, size - total, how);
        total += result > 0 ? result : 0;
    } while (result > 0 && total < size && (flags & NOW_ALL) && !is_packet && !how->is_peek && how->gift == NULL);

    if (result < 0 && total == 0) {
        return result == SOCKET_WRONG_KIND ? LINUX_BAD_VALUE : linux_stream_result(result, false);
    }
    *is_cut = is_packet && how->whole_size > total;
    return *is_cut && (flags & NOW_WHOLE_SIZE) ? how->whole_size : total;
}

int64_t linux_receive(uint64_t number, uint64_t data, uint64_t size, int flags, uint64_t address, uint64_t size_address) {
    struct Socket* socket;
    struct SocketAddress from;
    struct SocketRead how = { .from = &from };
    bool is_cut;
    int64_t result = get_socket(number, &socket);

    if (result != 0) {
        return result;
    }
    if (!user_memory_check(data, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    result = receive(number, socket, (uint8_t*) data, size, flags, &how, &is_cut);
    if (result >= 0) {
        // only for packets, others know who it is
        int64_t problem = give_address(address, size_address, socket, socket_kind(socket) == SOCKET_PACKETS ? &from : NULL);
        return problem != 0 ? problem : result;
    }
    return result;
}

// Copy the list, and check all places in it.
static int64_t read_message(uint64_t address, struct Message* message, bool is_receiving) {
    if (!user_memory_check(address, sizeof(*message), is_receiving)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(message, (const void*) address, sizeof(*message));
    if (message->count > MAX_LIST) {
        return LINUX_TOO_LONG_MESSAGE;
    }
    if (!user_memory_check(message->list, message->count * sizeof(struct ListItem), false)) {
        return LINUX_BAD_ADDRESS;
    }
    for (uint64_t i = 0; i < message->count; i++) {
        struct ListItem item = ((const struct ListItem*) message->list)[i];

        if (!user_memory_check(item.address, item.size, is_receiving)) {
            return LINUX_BAD_ADDRESS;
        }
    }
    return 0;
}

// Another thread can change the list at any time, so each item is copied and then checked
// again, right before it is used.
static bool get_item(const struct Message* message, uint64_t i, bool is_receiving, struct ListItem* item) {
    memcpy(item, (const struct ListItem*) message->list + i, sizeof(*item));
    return user_memory_check(item->address, item->size, is_receiving);
}

static int64_t send_parts(uint64_t number, struct Socket* socket, const struct Message* message, int flags) {
    int64_t total = 0;

    for (uint64_t i = 0; i < message->count; i++) {
        struct ListItem item;

        if (!get_item(message, i, false, &item)) {
            return total > 0 ? total : LINUX_BAD_ADDRESS;
        }
        int64_t result = item.size == 0 ? 0 : send(number, socket, (const void*) item.address, item.size, NULL, flags);

        if (result < 0) {
            return total > 0 ? total : result;
        }
        total += result;
        if ((uint64_t) result < item.size) {
            break;
        }
    }
    // sending nothing can still tell that the connection is gone
    return total > 0 ? total : send(number, socket, NULL, 0, NULL, flags);
}

// ---- Sending files ----

static void forget_files(struct Gift* gift) {
    struct FileGift* files = (struct FileGift*) gift;

    num_sent -= files->count;
    for (int i = 0; i < files->count; i++) {
        linux_release_file(files->files[i]);
    }
    memory_free(files);
}

static bool is_inside(const struct Gift* gift, const struct Socket* writer) {
    const struct FileGift* files = (const struct FileGift*) gift;

    for (int i = 0; i < files->count; i++) {
        const struct Stream* stream = files->files[i]->stream;

        if (stream != NULL && stream->kind == STREAM_SOCKET && socket_gets(stream->socket, writer, is_inside)) {
            return true;
        }
    }
    return false;
}

static int64_t add_files(struct FileGift* files, uint64_t numbers, uint64_t count) {
    if (count > (uint64_t) (MOST_FILES - files->count)) {
        return LINUX_BAD_VALUE;
    }
    for (uint64_t i = 0; i < count; i++) {
        uint32_t number;
        memcpy(&number, (const uint32_t*) numbers + i, sizeof(number));

        struct LinuxFile* file = linux_look_at_file(number);
        if (file == NULL) {
            return LINUX_BAD_FILE;
        }
        linux_keep_file(file);
        files->files[files->count++] = file;
        num_sent++;
    }
    return 0;
}

// Read what should be sent along. The gift stays NULL if that is nothing.
static int64_t read_extra(const struct Socket* socket, const struct Message* message, struct Gift** gift) {
    struct FileGift* files;
    int64_t problem = 0;

    *gift = NULL;
    if (message->extra_size < sizeof(struct ExtraStart)) {
        return 0;
    }
    if (socket_kind(socket) != SOCKET_LOCAL) {
        return LINUX_NOT_SUPPORTED;
    }
    if (!user_memory_check(message->extra, message->extra_size, false)) {
        return LINUX_BAD_ADDRESS;
    }
    files = memory_alloc(sizeof(*files));
    if (files == NULL) {
        return LINUX_NO_MEMORY;
    }
    files->gift.forget = forget_files;
    files->count = 0;

    for (uint64_t at = 0; problem == 0 && message->extra_size - at >= sizeof(struct ExtraStart);) {
        struct ExtraStart start;

        memcpy(&start, (const void*) (message->extra + at), sizeof(start));
        if (start.size < sizeof(start) || start.size > message->extra_size - at) {
            problem = LINUX_BAD_VALUE;
        } else if (start.level == EXTRA_LEVEL && start.type == EXTRA_FILES) {
            problem = add_files(files, message->extra + at + sizeof(start), (start.size - sizeof(start)) / sizeof(int32_t));
        } else if (start.level == EXTRA_LEVEL && start.type != EXTRA_OWNER) {
            problem = LINUX_BAD_VALUE;
        }
        at += (start.size + 7) / 8 * 8;
        if (at > message->extra_size) {
            break;
        }
    }
    // a socket that is only in something that it would have to read itself would stay forever
    if (problem == 0 && (num_sent > MOST_FILES_SENT || is_inside(&files->gift, socket))) {
        problem = LINUX_TOO_MANY_INSIDE;
    }
    if (problem != 0 || files->count == 0) {
        forget_files(&files->gift);
        return problem;
    }
    *gift = &files->gift;
    return 0;
}

// Linux never mixes what comes with files with what comes later. So it must be written at
// once. That is also right for a message, with or without a gift.
static int64_t send_whole(uint64_t number, struct Socket* socket, const struct Message* message, struct Gift* gift, int flags) {
    uint64_t most = socket_has_messages(socket) ? MESSAGE_MOST + 1 : WHOLE_SIZE;
    uint64_t size = 0;
    uint64_t used = 0;
    struct ListItem item;

    for (uint64_t i = 0; i < message->count && size < most; i++) {
        if (!get_item(message, i, false, &item)) {
            return LINUX_BAD_ADDRESS;
        }
        size += item.size < most - size ? item.size : most - size;
    }
    uint8_t* data = memory_alloc(size + 1);
    if (data == NULL) {
        return LINUX_NO_MEMORY;
    }
    for (uint64_t i = 0; i < message->count && used < size; i++) {
        uint64_t length = get_item(message, i, false, &item) ? item.size : 0;

        length = length < size - used ? length : size - used;
        memcpy(data + used, (const void*) item.address, length);
        used += length;
    }
    int64_t result = socket_write_gift(socket, data, used, gift, can_wait(number, flags));
    memory_free(data);
    return linux_stream_result(result, !(flags & NOW_NO_SIGNAL));
}

// Give the program the files. Returns how much of its room was used.
static uint64_t give_files(const struct FileGift* files, const struct Message* message, int flags, bool* is_cut) {
    uint64_t room = message->extra_size;
    int fitting = room <= sizeof(struct ExtraStart) ? 0 : (room - sizeof(struct ExtraStart)) / sizeof(int32_t) < (uint64_t) files->count
        ? (int) ((room - sizeof(struct ExtraStart)) / sizeof(int32_t)) : files->count;
    int done = 0;

    if (!user_memory_check(message->extra, sizeof(struct ExtraStart) + fitting * sizeof(int32_t), true)) {
        fitting = 0;
    }
    while (done < fitting) {
        int32_t number = linux_give_number(files->files[done], flags & GET_CLOSE_ON_START);

        if (number < 0) {
            break;
        }
        memcpy((void*) (message->extra + sizeof(struct ExtraStart) + done * sizeof(number)), &number, sizeof(number));
        done++;
    }
    *is_cut = done < files->count;
    if (done == 0) {
        return 0;
    }

    struct ExtraStart start = { sizeof(start) + done * sizeof(int32_t), EXTRA_LEVEL, EXTRA_FILES };
    memcpy((void*) message->extra, &start, sizeof(start));
    uint64_t used = (start.size + 7) / 8 * 8;
    return used < room ? used : room;
}

// A packet must be sent as a whole.
static int64_t send_packet(uint64_t number, struct Socket* socket, const struct Message* message, int flags) {
    uint8_t data[UDP_MAX_DATA];
    uint64_t size = 0;
    struct SocketAddress to;

    for (uint64_t i = 0; i < message->count; i++) {
        struct ListItem item;

        if (!get_item(message, i, false, &item)) {
            return LINUX_BAD_ADDRESS;
        }
        if (item.size > sizeof(data) - size) {
            return LINUX_TOO_LONG_MESSAGE;
        }
        memcpy(data + size, (const void*) item.address, item.size);
        size += item.size;
    }
    if (message->address != 0) {
        int64_t problem = read_address(message->address, message->address_size, socket, &to);
        if (problem != 0) {
            return problem;
        }
    }
    return send(number, socket, data, size, message->address != 0 ? &to : NULL, flags);
}

int64_t linux_send_message(uint64_t number, uint64_t address, int flags) {
    struct Socket* socket;
    struct Message message;
    int64_t problem = get_socket(number, &socket);

    if (problem == 0) {
        problem = read_message(address, &message, false);
    }
    if (problem != 0) {
        return problem;
    }
    struct Gift* gift;
    problem = read_extra(socket, &message, &gift);
    if (problem != 0) {
        return problem;
    }
    if (gift != NULL) {
        int64_t result = send_whole(number, socket, &message, gift, flags);

        if (result < 0 || (result == 0 && !socket_has_messages(socket))) {
            forget_files(gift);
        }
        return result;
    }
    if (socket_kind(socket) == SOCKET_PACKETS) {
        return send_packet(number, socket, &message, flags);
    }
    return socket_has_messages(socket) ? send_whole(number, socket, &message, NULL, flags) : send_parts(number, socket, &message, flags);
}

int64_t linux_send_messages(uint64_t number, uint64_t address, uint64_t count, int flags) {
    uint64_t done = 0;

    if (count > MAX_PACKETS) {
        count = MAX_PACKETS;
    }
    if (!user_memory_check(address, count * sizeof(struct MessageOfMany), true)) {
        return LINUX_BAD_ADDRESS;
    }
    while (done < count) {
        struct MessageOfMany* next = (struct MessageOfMany*) address + done;
        int64_t result = linux_send_message(number, (uint64_t) &next->message, flags);

        if (result < 0) {
            return done > 0 ? (int64_t) done : result;
        }
        next->done = result;
        done++;
    }
    return done;
}

static int64_t receive_parts(uint64_t number, struct Socket* socket, const struct Message* message, int flags, struct Gift** gift) {
    struct SocketRead how = { .takes_gift = true };
    uint64_t left = 0; // that came together with the gift
    int64_t total = 0;
    bool is_all_empty = true;
    bool is_cut;

    for (uint64_t i = 0; i < message->count; i++) {
        struct ListItem item;

        if (!get_item(message, i, true, &item)) {
            return total > 0 ? total : LINUX_BAD_ADDRESS;
        }
        if (item.size == 0) {
            continue;
        }
        if (*gift != NULL && left == 0) {
            break;
        }
        if (*gift != NULL && item.size > left) {
            item.size = left;
        }
        is_all_empty = false;
        bool must_wait = total == 0 || (flags & NOW_ALL);
        int64_t result = receive(number, socket, (uint8_t*) item.address, item.size, must_wait ? flags : flags | NOW_DONT_WAIT, &how, &is_cut);
        if (*gift == NULL) {
            *gift = how.gift;
            left = how.left;
        } else {
            left -= result > 0 ? result : 0;
        }
        if (result < 0) {
            return total > 0 ? total : result;
        }
        total += result;
        if ((uint64_t) result < item.size || (flags & NOW_PEEK)) {
            break;
        }
    }
    if (is_all_empty) {
        total = receive(number, socket, NULL, 0, flags, &how, &is_cut);
        *gift = how.gift;
    }
    return total;
}

static int64_t receive_packet(uint64_t number, struct Socket* socket, const struct Message* message, struct SocketAddress* from, int flags, struct Gift** gift, bool* is_cut) {
    uint64_t room = 0;
    uint64_t used = 0;
    struct SocketRead how = { .from = from, .takes_gift = true };

    for (uint64_t i = 0; i < message->count && room < MESSAGE_MOST; i++) {
        uint64_t size = ((const struct ListItem*) message->list)[i].size;
        room = size < MESSAGE_MOST - room ? room + size : MESSAGE_MOST;
    }
    uint8_t* data = memory_alloc(room + 1);
    if (data == NULL) {
        return LINUX_NO_MEMORY;
    }

    int64_t result = receive(number, socket, data, room, flags, &how, is_cut);
    *gift = how.gift;
    for (uint64_t i = 0; result > 0 && i < message->count && used < room && used < (uint64_t) result; i++) {
        struct ListItem item;
        memcpy(&item, (const struct ListItem*) message->list + i, sizeof(item));
        uint64_t left = ((uint64_t) result < room ? (uint64_t) result : room) - used;
        uint64_t length = item.size < left ? item.size : left;

        if (!user_memory_check(item.address, length, true)) {
            result = LINUX_BAD_ADDRESS;
            break;
        }
        memcpy((void*) item.address, data + used, length);
        used += length;
    }
    memory_free(data);
    return result;
}

int64_t linux_receive_message(uint64_t number, uint64_t address, int flags) {
    struct Socket* socket;
    struct Message message;
    struct SocketAddress from;
    bool is_cut = false;
    int64_t result = get_socket(number, &socket);

    if (result == 0) {
        result = read_message(address, &message, true);
    }
    if (result != 0) {
        return result;
    }
    struct Gift* gift = NULL;
    bool is_extra_cut = false;
    bool is_packet = socket_kind(socket) == SOCKET_PACKETS;
    result = socket_has_messages(socket) ? receive_packet(number, socket, &message, &from, flags, &gift, &is_cut)
        : receive_parts(number, socket, &message, flags, &gift);
    if (result < 0) {
        if (gift != NULL && !(flags & NOW_PEEK)) {
            forget_files(gift);
        }
        return result;
    }
    message.extra_size = gift != NULL ? give_files((const struct FileGift*) gift, &message, flags, &is_extra_cut) : 0;
    if (gift != NULL && !(flags & NOW_PEEK)) {
        forget_files(gift); // the program has its own numbers for them now
    }

    int64_t size = is_packet && message.address != 0 ? write_address(message.address, message.address_size, socket, &from) : 0;
    if (size < 0) {
        return size;
    }
    message.address_size = size;
    message.flags = (is_cut ? NOW_WHOLE_SIZE : 0) | (is_extra_cut ? EXTRA_IS_CUT : 0) | (flags & GET_CLOSE_ON_START);
    memcpy((void*) address, &message, sizeof(message));
    return result;
}

bool linux_list_is_message(uint64_t number) {
    const struct LinuxFile* file = linux_get_file(number);

    return file != NULL && file->stream != NULL && file->stream->kind == STREAM_SOCKET && socket_has_messages(file->stream->socket);
}

int64_t linux_use_list_message(uint64_t number, uint64_t list, uint64_t count, bool is_writing) {
    struct Message message = { .list = list, .count = count };
    struct Socket* socket = linux_get_file(number)->stream->socket;
    struct SocketAddress from;
    struct Gift* gift = NULL;
    uint64_t size = 0;
    bool is_cut;

    for (uint64_t i = 0; i < count; i++) {
        struct ListItem item;

        if (!get_item(&message, i, !is_writing, &item)) {
            return LINUX_BAD_ADDRESS;
        }
        size |= item.size;
    }
    if (size == 0) {
        return 0; // with a list, Linux does nothing then
    }
    if (is_writing) {
        return socket_kind(socket) == SOCKET_PACKETS ? send_packet(number, socket, &message, 0) : send_whole(number, socket, &message, NULL, 0);
    }
    int64_t result = receive_packet(number, socket, &message, &from, 0, &gift, &is_cut);
    if (gift != NULL) {
        forget_files(gift);
    }
    return result;
}

// ---- Settings ----

#define LEVEL_INTERNET 0
#define LEVEL_SOCKET 1
#define LEVEL_CONNECTION 6
#define LEVEL_IP6 41

#define SETTING_TYPE 3
#define SETTING_PROBLEM 4
#define SETTING_SEND_ROOM 7
#define SETTING_RECEIVE_ROOM 8
#define SETTING_OWNER 17 // of the other side
#define SETTING_RECEIVE_TIME 20
#define SETTING_SEND_TIME 21
#define SETTING_IS_LISTENING 30
#define SETTING_PROTOCOL 38
#define SETTING_FAMILY 39
#define SETTING_MAX_SEGMENT 2
#define SETTING_ONLY_IP6 26
#define SETTING_IMPORTANCE 67 // also harmless

#define ROOM 65536
#define MAX_SEGMENT 1460

struct Time {
    int64_t seconds;
    int64_t millionths;
};

// Settings that only change how fast something goes, or that are always like this here.
// It is fine to ignore these.
static bool is_harmless(int level, int setting) {
    static const uint64_t sockets = 1 << 1 | 1 << 2 | 1 << 5 | 1 << 6 | 1 << 7 | 1 << 8 | 1 << 9 | 1 << 10 | 1 << 12 | 1 << 13 | 1 << 15 | 1 << 18;
    static const uint64_t internet = 1 << 1 | 1 << 2 | 1 << 10 | 1 << 11;
    static const uint64_t connections = 1 << 1 | 1 << 2 | 1 << 3 | 1 << 4 | 1 << 5 | 1 << 6 | 1 << 9 | 1 << 10 | 1 << 12 | 1 << 18;
    static const uint64_t ip6 = 1 << 16 | 1 << 23 | 1 << 25;
    uint64_t known = level == LEVEL_SOCKET ? sockets : level == LEVEL_INTERNET ? internet : level == LEVEL_CONNECTION ? connections
        : level == LEVEL_IP6 ? ip6 : 0;

    if (level == LEVEL_IP6 && setting == SETTING_IMPORTANCE) {
        return true;
    }

    return setting >= 0 && setting < 64 && (known >> setting & 1);
}

int64_t linux_set_socket(uint64_t number, int level, int setting, uint64_t address, uint64_t size) {
    struct Socket* socket;
    struct Time time;
    int64_t problem = get_socket(number, &socket);

    if (problem != 0) {
        return problem;
    }
    if (level == LEVEL_SOCKET && (setting == SETTING_RECEIVE_TIME || setting == SETTING_SEND_TIME)) {
        if (size < sizeof(time)) {
            return LINUX_BAD_VALUE;
        }
        if (!user_memory_check(address, sizeof(time), false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(&time, (const void*) address, sizeof(time));
        if (time.millionths < 0 || time.millionths > 999999) {
            return LINUX_OUT_OF_RANGE;
        }

        // below 0 is not at all, and 0 is forever
        int64_t seconds = time.seconds < 0 ? 0 : time.seconds < 1000000 ? time.seconds : 1000000;
        uint32_t limit = time.seconds < 0 ? 1 : seconds * 1000 + (time.millionths + 999) / 1000;
        socket_set_limits(socket, setting == SETTING_RECEIVE_TIME ? &limit : NULL, setting == SETTING_SEND_TIME ? &limit : NULL);
        return 0;
    }
    bool is_only_ip6 = level == LEVEL_IP6 && setting == SETTING_ONLY_IP6 && get_family(socket) == FAMILY_IP6;
    if (!is_only_ip6 && !is_harmless(level, setting)) {
        return LINUX_NO_SUCH_SETTING;
    }
    if (is_only_ip6 && size >= sizeof(int32_t) && user_memory_check(address, sizeof(int32_t), false)) {
        struct SocketAddress ours;
        int32_t value;

        // too late once it has a port
        if (!socket_get_address(socket, false, &ours) || ours.port != 0) {
            return LINUX_BAD_VALUE;
        }
        memcpy(&value, (const void*) address, sizeof(value));
        socket_set_families(socket, value != 0 ? NET_IP6 : NET_BOTH);
        return 0;
    }
    return size < sizeof(int32_t) ? LINUX_BAD_VALUE : !user_memory_check(address, sizeof(int32_t), false) ? LINUX_BAD_ADDRESS : 0;
}

static int64_t get_setting(struct Socket* socket, int level, int setting, int32_t* value) {
    enum SocketKind kind = socket_kind(socket);

    *value = 0;
    if (level == LEVEL_SOCKET) {
        switch (setting) {
            case SETTING_TYPE: *value = kind == SOCKET_PACKETS ? TYPE_PACKETS : socket_has_messages(socket) ? TYPE_MESSAGES : TYPE_CONNECTION; return 0;
            case SETTING_PROBLEM: *value = -linux_stream_result(socket_take_problem(socket), false); return 0;
            case SETTING_SEND_ROOM:
            case SETTING_RECEIVE_ROOM: *value = ROOM; return 0;
            case SETTING_IS_LISTENING: *value = socket_is_listening(socket); return 0;
            case SETTING_PROTOCOL: *value = kind == SOCKET_LOCAL ? 0 : kind == SOCKET_PACKETS ? PROTOCOL_UDP : PROTOCOL_TCP; return 0;
            case SETTING_FAMILY: *value = get_family(socket); return 0;
        }
    }
    if (level == LEVEL_CONNECTION && setting == SETTING_MAX_SEGMENT) {
        *value = MAX_SEGMENT;
        return 0;
    }
    if (level == LEVEL_IP6 && setting == SETTING_ONLY_IP6 && get_family(socket) == FAMILY_IP6) {
        *value = socket_families(socket) == NET_IP6;
        return 0;
    }
    return is_harmless(level, setting) ? 0 : LINUX_NO_SUCH_SETTING;
}

int64_t linux_get_socket(uint64_t number, int level, int setting, uint64_t address, uint64_t size_address) {
    struct Socket* socket;
    struct Time time;
    struct SocketOwner owner;
    int32_t value;
    int32_t size;
    const void* answer = &value;
    int32_t answer_size = sizeof(value);
    int64_t problem = get_socket(number, &socket);

    if (problem != 0) {
        return problem;
    }
    if (!user_memory_check(size_address, sizeof(size), true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy(&size, (const void*) size_address, sizeof(size));
    if (size < 0) {
        return LINUX_BAD_VALUE;
    }

    if (level == LEVEL_SOCKET && (setting == SETTING_RECEIVE_TIME || setting == SETTING_SEND_TIME)) {
        uint32_t limits[2];

        socket_get_limits(socket, &limits[0], &limits[1]);
        uint32_t limit = limits[setting - SETTING_RECEIVE_TIME];
        time = (struct Time) { limit / 1000, limit % 1000 * 1000 };
        answer = &time;
        answer_size = sizeof(time);
    } else if (level == LEVEL_SOCKET && setting == SETTING_OWNER) {
        owner = socket_their_owner(socket);
        if (owner.program == 0) {
            owner = (struct SocketOwner) { 0, -1, -1 };
        }
        answer = &owner;
        answer_size = sizeof(owner);
    } else {
        problem = get_setting(socket, level, setting, &value);
        if (problem != 0) {
            return problem;
        }
    }
    if (size > answer_size) {
        size = answer_size;
    }
    if (!user_memory_check(address, size, true)) {
        return LINUX_BAD_ADDRESS;
    }
    memcpy((void*) address, answer, size);
    memcpy((void*) size_address, &size, sizeof(size));
    return 0;
}
