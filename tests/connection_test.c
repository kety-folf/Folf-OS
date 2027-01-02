// Tests for many connections at once, over a pretend network between this computer and
// itself that loses packets. Runs on the build machine: make test
#include "../src/impl/kernel/net.c"
#include "udp.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s (seed %d)\n", __FILE__, __LINE__, #condition, seed); \
        exit(1); \
    } \
} while (0)

static int seed = 0;
static uint64_t now = 1000;
static int allocated = 0;
static int fail_memory = 0; // chance out of 100

uint64_t timer_ms() { return now; }
void timer_rest() { now++; }
void* memory_alloc(size_t size) { if (rand() % 100 < fail_memory) return NULL; allocated++; return calloc(1, size); }
void memory_free(void* memory) { allocated -= memory != NULL; free(memory); }
enum NetResult dhcp_get_address(const uint8_t mac[6]) { (void) mac; return NET_NO_ADDRESS; }
enum NetResult dns_find(const char* name, bool is_ip6, struct NetAddress* address) { (void) name; (void) is_ip6; (void) address; return NET_BAD_NAME; }

static bool use_ip6 = false; // everything is tried with both
#define HOME (use_ip6 ? net_loop_address() : net_v4(NET_THIS_COMPUTER))
#define ANY net_v4(0)
#define PAIRS 10
#define SIZE 300000

static struct ConnectionInfo info(struct Connection* connection) {
    struct ConnectionInfo result;
    connection_get_info(connection, &result);
    return result;
}

// One step of time, in which the network may do something bad
static void step(int trouble) {
    now += 1 + rand() % 3;
    for (uint32_t i = 0; i < loop_count; i++) {
        uint32_t place = (loop_start + i) % LOOP_SIZE;
        if (rand() % 100 < trouble) {
            switch (rand() % 3) {
                case 0: loop[place].length = 0; break; // lost
                case 1: { // in another order
                    uint32_t other = (loop_start + rand() % loop_count) % LOOP_SIZE;
                    __typeof__(loop[0]) old = loop[place];
                    loop[place] = loop[other]; loop[other] = old;
                    break;
                }
                case 2: if (loop_count < LOOP_SIZE) loop[(loop_start + loop_count++) % LOOP_SIZE] = loop[place]; // twice
            }
        }
    }
    net_poll();
}

static uint8_t byte_of(int pair, int side, uint32_t place) { return place * 7 + (place >> 8) * 3 + (place >> 16) + pair * 31 + side * 101; }

struct Side {
    struct Connection* connection;
    uint32_t to_send, sent, to_get, got;
    bool is_closed;
};

static void use(struct Side* side, int pair, int number) {
    uint8_t data[5000];
    struct ConnectionInfo now_info;
    if (side->connection == NULL || side->is_closed) return;
    now_info = info(side->connection);
    CHECK(now_info.state != CONNECTION_LOST);
    if (now_info.state != CONNECTION_OPEN) return;
    if (rand() % 3) {
        uint32_t length = rand() % sizeof(data), done;
        if (length > side->to_send - side->sent) length = side->to_send - side->sent;
        for (uint32_t i = 0; i < length; i++) data[i] = byte_of(pair, number, side->sent + i);
        done = connection_write(side->connection, data, length);
        CHECK(done <= length && (done == length || done == now_info.room));
        side->sent += done;
        if (side->sent == side->to_send && !now_info.is_ending) connection_end(side->connection);
    }
    if (rand() % 3) {
        uint32_t length = rand() % sizeof(data), done;
        uint8_t same[5000];
        uint32_t peeked = connection_peek(side->connection, same, length);
        done = connection_read(side->connection, data, length);
        CHECK(done == peeked && memcmp(same, data, done) == 0 && done == (length < now_info.waiting ? length : now_info.waiting));
        for (uint32_t i = 0; i < done; i++) CHECK(data[i] == byte_of(pair, 1 - number, side->got + i));
        side->got += done;
        CHECK(side->got <= side->to_get);
    }
    now_info = info(side->connection);
    if (now_info.is_ended && now_info.waiting == 0 && now_info.is_ending) {
        CHECK(side->got == side->to_get);
        connection_close(side->connection);
        side->is_closed = true;
    }
}

// Many connections send a lot both ways, at the same time.
static void test_transfer(int trouble) {
    struct Side sides[PAIRS][2] = { 0 };
    uint16_t ports[PAIRS];
    struct Connection* listener = connection_listen(rand() % 2 ? HOME : ANY, NET_BOTH, 8000, PAIRS);
    uint64_t start = now;
    int left = PAIRS * 2;

    CHECK(listener != NULL && connection_listen(ANY, NET_BOTH, 8000, 1) == NULL && connection_start(HOME, 9, 8000) == NULL);
    for (int i = 0; i < PAIRS; i++) {
        sides[i][0].connection = connection_start(HOME, 8000, 0);
        CHECK(sides[i][0].connection != NULL);
        ports[i] = info(sides[i][0].connection).our_port;
        sides[i][0].to_send = sides[i][1].to_get = rand() % 4 ? rand() % (trouble > 10 ? 30000 : SIZE) : rand() % 3;
        sides[i][1].to_send = sides[i][0].to_get = rand() % 4 ? rand() % (trouble > 10 ? 30000 : SIZE) : rand() % 3;
    }
    while (left > 0) {
        step(trouble);
        struct Connection* visitor = connection_accept(listener);
        if (visitor != NULL) {
            struct ConnectionInfo about = info(visitor);
            int i = 0;
            CHECK(net_is_same(about.their_address, HOME) && net_is_same(about.our_address, HOME) && about.our_port == 8000);
            while (i < PAIRS && ports[i] != about.their_port) i++;
            CHECK(i < PAIRS && sides[i][1].connection == NULL);
            sides[i][1].connection = visitor;
        }
        left = 0;
        for (int i = 0; i < PAIRS; i++) for (int j = 0; j < 2; j++) { use(&sides[i][j], i, j); left += !sides[i][j].is_closed; }
        CHECK(now - start < 2000000);
    }
    connection_close(listener);
    for (int i = 0; i < 100; i++) { now += 1000; net_poll(); }
    CHECK(allocated == 0);
}

static void test_refused() {
    struct Connection* connection = connection_start(HOME, 81, 0);
    for (int i = 0; i < 3; i++) step(0);
    CHECK(info(connection).state == CONNECTION_LOST && info(connection).problem == NET_REFUSED);
    connection_close(connection);
    // a closed listener lets go of its visitors
    struct Connection* listener = connection_listen(ANY, NET_BOTH, 82, 1);
    connection = connection_start(HOME, 82, 0);
    struct Connection* second = connection_start(HOME, 82, 0);
    for (int i = 0; i < 20; i++) step(0);
    CHECK(info(connection).state == CONNECTION_OPEN && info(second).state == CONNECTION_STARTING && info(listener).has_visitor);
    connection_close(listener);
    for (int i = 0; i < 2000; i++) step(0);
    CHECK(info(connection).state == CONNECTION_LOST && info(connection).problem == NET_CLOSED && info(second).problem == NET_REFUSED);
    connection_close(connection); connection_close(second);
    // others on the network can't pretend to be this computer
    struct Connection* other = connection_start(net_v4(0x08080808), 80, 0);
    step(0);
    CHECK(info(other).problem == NET_NO_CARD);
    connection_close(other);
    CHECK(allocated == 0);
}

// Closing with something unread, or while the other side still sends
static void test_cut() {
    for (int kind = 0; kind < 3; kind++) {
        uint8_t data[1000] = { 0 };
        struct Connection* listener = connection_listen(ANY, NET_BOTH, 90, 1);
        struct Connection* one = connection_start(HOME, 90, 0);
        for (int i = 0; i < 5; i++) step(0);
        struct Connection* two = connection_accept(listener);
        CHECK(two != NULL && connection_write(one, data, 1000) == 1000);
        for (int i = 0; i < 5; i++) step(0);
        CHECK(info(two).waiting == 1000);
        if (kind == 0) connection_close(two); // unread
        if (kind == 1) connection_cut(two);
        if (kind == 2) { connection_read(two, data, 1000); connection_close(two); for (int i = 0; i < 5; i++) step(0); CHECK(info(one).is_ended && info(one).state == CONNECTION_OPEN); connection_write(one, data, 5); }
        for (int i = 0; i < 5; i++) step(0);
        CHECK(info(one).state == CONNECTION_LOST && info(one).problem == NET_CLOSED);
        connection_close(one); connection_close(listener);
        for (int i = 0; i < 100; i++) { now += 1000; net_poll(); }
        CHECK(allocated == 0);
    }
}

// A reader that takes a long break must not lose the connection.
static void test_slow_reader() {
    static uint8_t data[CONNECTION_ROOM * 3];
    struct Connection* listener = connection_listen(ANY, NET_BOTH, 91, 1);
    struct Connection* one = connection_start(HOME, 91, 0);
    for (int i = 0; i < 5; i++) step(0);
    struct Connection* two = connection_accept(listener);
    uint32_t sent = 0, got = 0;
    for (int i = 0; i < 400000; i++) { now++; net_poll(); sent += connection_write(one, data, sizeof(data) - sent); }
    CHECK(info(one).state == CONNECTION_OPEN && sent < sizeof(data) && sent > CONNECTION_ROOM);
    for (int i = 0; i < 100000 && got < sizeof(data); i++) { step(0); sent += connection_write(one, data, sizeof(data) - sent); got += connection_read(two, data, 7000); }
    CHECK(got == sizeof(data));
    connection_cut(one); connection_cut(two); connection_cut(listener);
    CHECK(allocated == 0);
}

// Too many, or no memory: an answer, but never a crash
static void test_full() {
    struct Connection* many[100];
    int count = 0;
    while (count < 100 && (many[count] = connection_listen(ANY, NET_BOTH, 0, 5)) != NULL) count++;
    CHECK(count == 64);
    while (count > 0) connection_close(many[--count]);
    CHECK(allocated == 0);
    fail_memory = 30;
    for (int round = 0; round < 300; round++) {
        struct Connection* listener = connection_listen(ANY, NET_BOTH, 92, 5);
        struct Connection* one = connection_start(HOME, 92, 0);
        for (int i = 0; i < 20; i++) step(5);
        struct Connection* two = listener ? connection_accept(listener) : NULL;
        if (two) connection_close(two);
        if (one) connection_close(one);
        if (listener) connection_close(listener);
    }
    fail_memory = 0;
    for (int i = 0; i < 100; i++) { now += 1000; net_poll(); }
    CHECK(allocated == 0);
}

// Packets that are nearly right, to every kind of connection
static void test_noise() {
    for (int round = 0; round < 20000; round++) {
        seed = round; srand(seed);
        struct Connection* listener = connection_listen(ANY, NET_BOTH, 93, 3);
        struct Connection* one = connection_start(HOME, 93, 5000);
        struct Connection* two = NULL;
        uint8_t data[300];
        for (int i = 0; i < 40; i++) {
            step(10);
            if (two == NULL) two = connection_accept(listener);
            if (loop_count > 0 && loop_count < LOOP_SIZE) { // damage a copy of a real one
                uint32_t from = (loop_start + rand() % loop_count) % LOOP_SIZE, to = (loop_start + loop_count++) % LOOP_SIZE;
                loop[to] = loop[from];
                uint32_t start = use_ip6 ? 40 : 20;
                if (loop[to].length >= start + 20) {
                    uint8_t* packet = loop[to].data + start;
                    uint32_t size = loop[to].length - start;
                    for (int j = rand() % 3; j >= 0; j--) packet[4 + rand() % (size - 4)] = rand();
                    set16(packet + 16, 0);
                    // ::1 twice adds 2 to the sum
                    set16(packet + 16, use_ip6 ? net_finish_sum(net_add_to_sum(6 + size + 2, packet, size)) : full_checksum(6, NET_THIS_COMPUTER, NET_THIS_COMPUTER, packet, size));
                }
            }
            struct Connection* some = rand() % 2 ? one : two;
            if (some) { if (rand() % 2) connection_write(some, data, rand() % 300); else connection_read(some, data, rand() % 300); }
            if (rand() % 100 == 0) connection_end(one);
        }
        connection_close(one); if (two) connection_close(two);
        connection_close(listener);
        connections_init(); loop_count = 0;
        CHECK(allocated == 0);
    }
}

static void test_udp() {
    static struct UdpPort one, two, third;
    memset(&one, 0, sizeof(one)); memset(&two, 0, sizeof(two)); memset(&third, 0, sizeof(third));
    one.families = two.families = third.families = NET_BOTH;
    one.our_port = 700; one.our_address = HOME;
    two.their_address = HOME; two.their_port = 700;
    CHECK(udp_port_open(&one) && udp_port_open(&two) && two.our_port >= 49152);
    third.our_port = 700; CHECK(!udp_port_open(&third));
    for (int i = 0; i < 10; i++) { uint8_t byte = i; CHECK(udp_port_send(&two, HOME, 700, &byte, 1) == NET_OK); }
    net_poll();
    for (int i = 0; i < UDP_QUEUE_SIZE; i++) {
        const struct UdpPacket* packet = udp_port_first(&one);
        CHECK(packet && packet->length == 1 && packet->data[0] == i && net_is_same(packet->from, HOME) && packet->from_port == two.our_port);
        udp_port_next(&one);
    }
    CHECK(udp_port_first(&one) == NULL);
    CHECK(udp_port_send(&one, HOME, two.our_port, (const uint8_t*) "", 0) == NET_OK);
    net_poll();
    CHECK(udp_port_first(&two) && udp_port_first(&two)->length == 0);
    udp_port_close(&one); udp_port_close(&two);
}

// The same port for both kinds, or once for each
static void test_families() {
    struct Connection* old = connection_listen(ANY, NET_IP4, 94, 1);
    CHECK(old && !connection_listen(ANY, NET_BOTH, 94, 1) && !connection_listen(net_v4(NET_THIS_COMPUTER), NET_BOTH, 94, 1));
    struct Connection* one = connection_start(net_loop_address(), 94, 0);
    for (int i = 0; i < 5; i++) step(0);
    CHECK(info(one).problem == NET_REFUSED);
    struct Connection* new = connection_listen(ANY, NET_IP6, 94, 1);
    CHECK(new);
    struct Connection* two = connection_start(net_loop_address(), 94, 0);
    struct Connection* three = connection_start(net_v4(NET_THIS_COMPUTER), 94, 0);
    for (int i = 0; i < 5; i++) step(0);
    struct Connection* visitors[2] = { connection_accept(new), connection_accept(old) };
    CHECK(visitors[0] && visitors[1] && net_is_same(info(visitors[0]).their_address, net_loop_address()) && net_is_v4(info(visitors[1]).their_address));
    struct Connection* all[] = { old, new, one, two, three, visitors[0], visitors[1] };
    for (int i = 0; i < 7; i++) connection_cut(all[i]);
    connections_init(); loop_count = 0;
    CHECK(allocated == 0);
}

static void test_all() {
    test_refused();
    test_cut();
    test_slow_reader();
    test_full();
    test_udp();
    for (seed = 0; seed < 60; seed++) { srand(seed); test_transfer(seed % 4 * 5); }
    test_noise();
}
int main() {
    net_init(NULL);
    test_families();
    // both kinds at the same time
    fflush(stdout);
    pid_t child = fork();
    use_ip6 = child == 0;
    test_all();
    if (child == 0) _exit(0);
    int status;
    CHECK(waitpid(child, &status, 0) == child && status == 0);
    printf("connections: all tests passed\n");
    return 0;
}
