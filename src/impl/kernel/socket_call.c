#include "socket_call.h"
#include "keyboard.h"
#include "net.h"
#include "open_files.h"
#include "sockets.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

#include <stdbool.h>
#include <stddef.h>

#define NAME_SIZE 256
#define MOST_TO_WAIT_FOR 32
#define MY_INPUT -1
#define MOST_WAITING 16

// Names of our own programs start with a zero, so that they never look like the path
// of a file. Linux programs can use them too (as an "abstract" name).
static int64_t read_name(const char* text, struct SocketAddress* address) {
    size_t length = strlen(text);

    if (length == 0 || length > SOCKET_NAME_SIZE - 1) {
        return PROBLEM_BAD_PATH;
    }
    *address = (struct SocketAddress) { .name_length = length + 1 };
    memcpy(address->name + 1, text, length);
    return 0;
}

// A file number for it. If there is none left, it is closed.
static int64_t add(struct Socket* socket) {
    struct Stream* stream = stream_make_socket(socket);

    if (stream == NULL) {
        socket_close(socket);
        return PROBLEM_NO_MEMORY;
    }
    int64_t number = open_files_add(stream);
    if (number < 0) {
        stream_release(stream);
    }
    return number;
}

static struct Socket* get_socket(uint64_t number) {
    const struct Stream* stream = open_files_get_pipe(number, false);

    return stream != NULL && stream->kind == STREAM_SOCKET ? stream->socket : NULL;
}

int64_t socket_call_connect(uint64_t name_address, uint64_t port) {
    char name[NAME_SIZE];
    struct SocketAddress to = { .port = port };
    int64_t result;

    if (!user_memory_copy_text(name_address, name, sizeof(name))) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (port > UINT16_MAX) {
        return PROBLEM_BAD_CALL;
    }
    if (port == 0) {
        result = read_name(name, &to);
        if (result != 0) {
            return result;
        }
    } else {
        result = problem_from_stream(socket_find(name, &to.address));
        if (result != 0 || tasks_current()->is_stop_wanted) {
            return result;
        }
    }

    struct Socket* socket = socket_make(port == 0 ? SOCKET_LOCAL : SOCKET_CONNECTION);
    if (socket == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    result = socket_connect(socket, &to, true);
    if (result != 0) {
        socket_close(socket);
        return problem_from_stream(result);
    }
    return add(socket);
}

int64_t socket_call_serve(uint64_t name_address, uint64_t port) {
    char name[NAME_SIZE] = "";
    struct SocketAddress address = { .port = port };
    bool is_local = port == 0;

    if (name_address != 0 && !user_memory_copy_text(name_address, name, sizeof(name))) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (port > UINT16_MAX) {
        return PROBLEM_BAD_CALL;
    }
    if (is_local) {
        int64_t problem = read_name(name, &address);
        if (problem != 0) {
            return problem;
        }
    } else if (name_address != 0) {
        if (strcmp(name, "localhost") != 0) {
            return PROBLEM_BAD_CALL;
        }
        address.address = NET_THIS_COMPUTER;
    }

    struct Socket* socket = socket_make(is_local ? SOCKET_LOCAL : SOCKET_CONNECTION);
    if (socket == NULL) {
        return PROBLEM_NO_MEMORY;
    }
    int64_t result = socket_name(socket, &address);
    if (result == 0) {
        result = socket_listen(socket, MOST_WAITING);
    }
    if (result != 0) {
        socket_close(socket);
        return problem_from_stream(result);
    }
    return add(socket);
}

int64_t socket_call_accept(uint64_t number) {
    struct Socket* socket = get_socket(number);
    struct Socket* visitor;

    if (socket == NULL) {
        return PROBLEM_BAD_FILE;
    }
    int64_t result = socket_accept(socket, &visitor, true);
    return result == 0 ? add(visitor) : problem_from_stream(result);
}

// Returns 1, 0 or a problem.
static int64_t is_ready(int32_t number) {
    const struct Stream* stream = number == MY_INPUT ? tasks_current()->input : open_files_get_pipe(number, false);

    if (stream != NULL) {
        return stream_can_read(stream);
    }
    if (number == MY_INPUT) {
        return tasks_is_foreground() && keyboard_has_typed();
    }
    return open_files_is_open(number) ? 1 : PROBLEM_BAD_FILE; // files never have to be waited for
}

int64_t socket_call_wait(uint64_t list_address, uint64_t count, int64_t time) {
    uint64_t start = timer_ms();

    if (count > MOST_TO_WAIT_FOR) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(list_address, count * sizeof(int32_t), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    while (true) {
        net_poll();
        for (uint64_t i = 0; i < count; i++) {
            int32_t number;

            memcpy(&number, (const int32_t*) list_address + i, sizeof(number));
            int64_t result = is_ready(number);
            if (result != 0) {
                return result < 0 ? result : (int64_t) i;
            }
        }
        if ((time >= 0 && timer_ms() - start >= (uint64_t) time) || tasks_current()->is_stop_wanted) {
            return count;
        }
        timer_rest();
    }
}

int64_t socket_call_end_writing(uint64_t number) {
    struct Socket* socket = get_socket(number);

    return socket == NULL ? PROBLEM_BAD_FILE : problem_from_stream(socket_end(socket, false, true));
}

int64_t socket_call_who(uint64_t number, uint64_t address) {
    // the same as in programs/lib/connect.h
    struct {
        uint8_t address[4];
        uint32_t port;
    } who = { 0 };
    const struct Socket* socket = get_socket(number);
    struct SocketAddress theirs;

    if (socket == NULL) {
        return PROBLEM_BAD_FILE;
    }
    if (!user_memory_check(address, sizeof(who), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (!socket_get_address(socket, true, &theirs)) {
        return PROBLEM_NOT_CONNECTED;
    }
    if (socket_kind(socket) == SOCKET_CONNECTION) {
        for (int i = 0; i < 4; i++) {
            who.address[i] = theirs.address >> (24 - 8 * i);
        }
        who.port = theirs.port;
    }
    memcpy((void*) address, &who, sizeof(who));
    return 0;
}
