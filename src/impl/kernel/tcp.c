#include "tcp.h"
#include "connections.h"
#include "timer.h"

#include <stddef.h>

// One conversation, for code that wants to wait.

#define CLOSE_TIME 1500

static struct Connection* connection = NULL;

static struct ConnectionInfo get_info() {
    struct ConnectionInfo info = { .state = CONNECTION_LOST, .problem = NET_CLOSED };

    if (connection != NULL) {
        connection_get_info(connection, &info);
    }
    return info;
}

enum NetResult tcp_connect(struct NetAddress address, uint16_t port, uint32_t limit) {
    struct ConnectionInfo info;
    uint64_t start = timer_ms();

    tcp_close(); // in case the last one was forgotten
    connection = connection_start(address, port, 0);
    if (connection == NULL) {
        return NET_SEND_FAILED;
    }

    while (true) {
        net_poll();
        info = get_info();
        if (info.state != CONNECTION_STARTING) {
            return info.state == CONNECTION_OPEN ? NET_OK : info.problem;
        }
        if (net_is_stopped()) {
            return NET_STOPPED;
        }
        if (limit != 0 && timer_ms() - start >= limit) {
            return NET_TIMEOUT;
        }
        timer_rest();
    }
}

enum NetResult tcp_send(const uint8_t* data, uint32_t length) {
    uint32_t done = 0;

    while (true) {
        if (connection != NULL) {
            done += connection_write(connection, data + done, length - done);
        }
        net_poll();

        struct ConnectionInfo info = get_info();
        if (info.state != CONNECTION_OPEN) {
            return info.problem;
        }
        if (done == length && info.is_delivered) {
            return NET_OK;
        }
        if (net_is_stopped()) {
            return NET_STOPPED;
        }
        timer_rest();
    }
}

enum NetResult tcp_receive(uint64_t until, uint8_t* data, uint32_t size, uint32_t* length) {
    *length = 0;

    while (true) {
        net_poll();

        struct ConnectionInfo info = get_info();
        if (info.waiting > 0) {
            *length = connection_read(connection, data, size);
            return NET_OK;
        }
        if (info.state != CONNECTION_OPEN) {
            return info.problem;
        }
        if (info.is_ended) {
            return NET_OK;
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
    struct ConnectionInfo info = get_info();

    if (connection == NULL) {
        return;
    }
    if (info.state != CONNECTION_OPEN || !info.is_ended) {
        connection_cut(connection); // they may still be sending, so tell them to stop
    } else {
        uint64_t until = timer_ms() + CLOSE_TIME;

        connection_end(connection);
        info = get_info();
        while (info.state == CONNECTION_OPEN && !info.is_delivered && timer_ms() < until) {
            net_poll();
            timer_rest();
            info = get_info();
        }
        connection_close(connection);
    }
    connection = NULL;
}
