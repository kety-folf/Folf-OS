// Tests for secure connections, with a pretend server that also misbehaves.
// Runs on the build machine: make test
#include "../src/impl/kernel/tls.c"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d (round %d): %s\n", __FILE__, __LINE__, round_number, #condition); \
        exit(1); \
    } \
} while (0)

#ifndef ROUNDS
#define ROUNDS 3000 // more finds more, but takes longer
#endif

static int round_number = 0;
static uint64_t now = 0;
uint64_t timer_ms() { return now; }
void timer_rest() { now++; }
void random_bytes(uint8_t* data, size_t size) { while (size--) *data++ = rand(); }

// ---- Pretend server ----

static struct {
    // how to misbehave
    bool wrong_proof, no_goodbye, zero_key, silent, wrong_session, wrong_cipher, old_version, early_data, alert, half_key_change;
    int skip, big_certificate, new_keys, tickets, empty;
    long flip, cut; // a place in everything it sends, or -1
    int noise; // chance out of 100 to damage bytes before they are locked

    uint8_t wire[400000];
    uint32_t size, read;
    bool is_closed;
    struct Keys send, receive;
    struct Sha256 messages;
    uint8_t ours[32], theirs[32], next_ours[32], next_theirs[32];
    int state;
    char got[4000];
    uint32_t got_size;
    bool got_goodbye;
    char name[300];
    uint8_t body[40000];
    uint32_t body_size;
} server;

static void put_record(uint8_t type, const uint8_t* data, uint32_t length) {
    uint8_t* r = server.wire + server.size;
    CHECK(length <= 16384 && server.size + length + 100 < sizeof(server.wire));
    memcpy(r + 5, data, length);
    if (server.noise && length) for (uint32_t i = 0; i < length; i++) if (rand() % 1000 < server.noise) r[5 + i] = rand();
    r[0] = type; set16(r + 1, 0x0303); set16(r + 3, length);
    if (server.send.is_on) {
        uint8_t nonce[12];
        r[5 + length++] = type;
        for (int i = rand() % 3 ? 0 : rand() % 50; i > 0; i--) r[5 + length++] = 0;
        r[0] = 23; set16(r + 3, length + 16);
        next_nonce(&server.send, nonce);
        cipher_lock(server.send.key, nonce, r, 5, r + 5, length, r + 5 + length);
        length += 16;
    }
    server.size += 5 + length;
}

static uint8_t flight[200000];
static uint32_t flight_size;
static void add_message(uint8_t type, const uint8_t* body, uint32_t length) {
    if (server.skip == type) return;
    uint8_t* m = flight + flight_size;
    set32(m, (uint32_t) type << 24 | length);
    memcpy(m + 4, body, length);
    sha256_add(&server.messages, m, 4 + length);
    flight_size += 4 + length;
}
static void send_flight() {
    for (uint32_t i = 0; i < flight_size;) {
        uint32_t length = 1 + rand() % (rand() % 2 ? 100 : 16384);
        if (length > flight_size - i) length = flight_size - i;
        put_record(22, flight + i, length);
        i += length;
    }
    flight_size = 0;
}

static void answer_hello(const uint8_t* m, uint32_t length) {
    static const uint8_t zeros[32] = { 0 };
    uint8_t body[200], key[32], public_key[32], shared[32], hash[32], nothing[32], secret[32], next[32];
    const uint8_t* their_key = NULL;
    CHECK(m[0] == 1 && get16(m + 2) == length - 4 && get16(m + 4) == 0x0303 && m[38] == 32 && get16(m + 71) == 2 && get16(m + 73) == 0x1303);
    CHECK(get16(m + 77) == length - 79);
    server.name[0] = 0;
    for (uint32_t i = 79; i < length; i += 4 + get16(m + i + 2)) {
        CHECK(i + 4 + get16(m + i + 2) <= length);
        if (get16(m + i) == 51) their_key = m + i + 10;
        if (get16(m + i) == 0) { uint32_t n = get16(m + i + 7); CHECK(n + 5 == get16(m + i + 2)); memcpy(server.name, m + i + 9, n); server.name[n] = 0; }
    }
    CHECK(their_key);
    sha256_add(&server.messages, m, length);

    random_bytes(key, 32);
    x25519_public_key(key, public_key);
    if (server.zero_key) memset(public_key, 0, 32);
    set16(body, 0x0303); random_bytes(body + 2, 32); body[34] = 32; memcpy(body + 35, m + 39, 32);
    if (server.wrong_session) body[40] ^= 1;
    set16(body + 67, server.wrong_cipher ? 0x1301 : 0x1303); body[69] = 0; set16(body + 70, 46);
    set16(body + 72, 43); set16(body + 74, 2); set16(body + 76, server.old_version ? 0x0303 : 0x0304);
    set16(body + 78, 51); set16(body + 80, 36); set16(body + 82, 29); set16(body + 84, 32); memcpy(body + 86, public_key, 32);
    add_message(2, body, 118);
    if (server.half_key_change) { uint8_t extra[10] = { 0 }; add_message(8, extra, 2); put_record(22, flight, flight_size); flight_size = 0; } else send_flight();
    uint8_t one = 1;
    if (rand() % 2) put_record(20, &one, 1);

    x25519_secret(key, their_key, shared);
    sha256("", 0, nothing);
    sha256_with_key(zeros, 32, zeros, 32, secret);
    make_secret(secret, "derived", nothing, 32, next, 32);
    sha256_with_key(next, 32, shared, 32, secret);
    sha256_finish(&server.messages, hash);
    make_secret(secret, "c hs traffic", hash, 32, server.theirs, 32);
    make_secret(secret, "s hs traffic", hash, 32, server.ours, 32);
    use_secret(&server.send, server.ours); use_secret(&server.receive, server.theirs);

    static uint8_t certificate[70000];
    if (server.alert) { uint8_t alert[2] = { 2, 40 }; put_record(21, alert, 2); return; }
    if (server.early_data) put_record(23, body, 5);
    set16(body, 0);
    add_message(8, body, 2);
    random_bytes(certificate, 100);
    add_message(11, certificate, server.big_certificate ? server.big_certificate : 2000 + rand() % 4000);
    add_message(15, certificate, 260);
    make_proof(server.ours, &server.messages, body);
    if (server.wrong_proof) body[31] ^= 128;
    add_message(20, body, 32);
    send_flight();

    make_secret(secret, "derived", nothing, 32, next, 32);
    sha256_with_key(next, 32, zeros, 32, secret);
    sha256_finish(&server.messages, hash);
    make_secret(secret, "s ap traffic", hash, 32, server.next_ours, 32);
    make_secret(secret, "c ap traffic", hash, 32, server.next_theirs, 32);
    use_secret(&server.send, server.next_ours);
    server.state = 1;
}

static void send_body() {
    uint8_t ticket[300] = { 4, 0, 0, 200 };
    for (int i = 0; i < server.tickets; i++) { put_record(22, ticket, 50); put_record(22, ticket + 50, 154); }
    for (int i = 0; i < server.empty; i++) put_record(23, ticket, 0);
    for (uint32_t i = 0; i < server.body_size;) {
        uint32_t length = 1 + rand() % 16384;
        if (length > server.body_size - i) length = server.body_size - i;
        put_record(23, server.body + i, length);
        i += length;
        if (server.new_keys > 0) {
            uint8_t change[5] = { 24, 0, 0, 1, server.new_keys-- % 2 };
            put_record(22, change, 5);
            use_next_secret(&server.send);
        }
    }
    uint8_t goodbye[2] = { 1, 0 };
    if (!server.no_goodbye) put_record(21, goodbye, 2);
    server.is_closed = true;
}

enum NetResult tcp_connect(struct NetAddress address, uint16_t port, uint32_t limit) { (void) limit; return address.bytes[15] == 1 && port == 443 ? NET_OK : NET_REFUSED; }
void tcp_close() {}

enum NetResult tcp_send(const uint8_t* data, uint32_t length) {
    static uint8_t r[17000];
    CHECK(length >= 5 && get16(data + 3) == length - 5 && length < sizeof(r));
    memcpy(r, data, length);
    length -= 5;
    uint8_t type = r[0];
    if (server.receive.is_on) {
        uint8_t nonce[12];
        CHECK(type == 23 && length > 16);
        length -= 16;
        next_nonce(&server.receive, nonce);
        if (!cipher_unlock(server.receive.key, nonce, r, 5, r + 5, length, r + 5 + length)) { CHECK(server.noise || server.flip >= 0); return NET_OK; }
        type = r[5 + --length];
    }
    if (server.silent) return NET_OK;
    if (type == 21) { server.got_goodbye = length == 2 && r[6] == 0; return NET_OK; }
    if (server.state == 0) { CHECK(type == 22); answer_hello(r + 5, length); return NET_OK; }
    if (server.state == 1) {
        uint8_t proof[32];
        make_proof(server.theirs, &server.messages, proof);
        CHECK(type == 22 && r[5] == 20 && length == 36 && memcmp(r + 9, proof, 32) == 0);
        use_secret(&server.receive, server.next_theirs);
        server.state = 2;
        return NET_OK;
    }
    if (type == 22) { CHECK(length == 5 && r[5] == 24 && r[9] == 0); use_next_secret(&server.receive); return NET_OK; }
    CHECK(type == 23 && server.got_size + length < sizeof(server.got));
    memcpy(server.got + server.got_size, r + 5, length);
    server.got_size += length;
    server.got[server.got_size] = 0;
    if (server.got_size >= 4 && memcmp(server.got + server.got_size - 4, "END!", 4) == 0) send_body();
    return NET_OK;
}

enum NetResult tcp_receive(uint64_t until, uint8_t* data, uint32_t size, uint32_t* length) {
    uint32_t end = server.cut >= 0 && server.cut < (long) server.size ? (uint32_t) server.cut : server.size;
    uint32_t left = end > server.read ? end - server.read : 0;
    *length = 0;
    CHECK(size > 0);
    if (left == 0) {
        if (server.is_closed || server.cut >= 0) return NET_OK;
        now = until;
        return NET_TIMEOUT;
    }
    if (rand() % 20 == 0) { now = until; return NET_TIMEOUT; } // slow network
    *length = 1 + rand() % 5000;
    if (*length > left) *length = left;
    if (*length > size) *length = size;
    memcpy(data, server.wire + server.read, *length);
    if (server.flip >= server.read && server.flip < server.read + *length) data[server.flip - server.read] ^= 1 << rand() % 8;
    server.read += *length;
    return NET_OK;
}

// ---- Tests ----

static uint8_t got[50000];
static uint32_t got_size;

static void reset() {
    tls_close(); // the last test's connection, while its server is still there
    memset(&server, 0, sizeof(server));
    sha256_start(&server.messages);
    server.flip = server.cut = -1;
    server.body_size = rand() % 40000;
    random_bytes(server.body, server.body_size);
    got_size = 0;
}

static enum NetResult connect() {
    return tls_connect((struct NetAddress) { .bytes = { [15] = 1 } }, 443, 0, "example.com");
}

static enum NetResult read_all() {
    uint64_t end = now + 100000;
    while (now < end) {
        uint32_t length, size = 1 + rand() % 5000;
        enum NetResult result = tls_receive(now + 100, got + got_size, size, &length);
        CHECK(length <= size);
        if (result == NET_TIMEOUT) continue;
        if (result != NET_OK || length == 0) return result;
        got_size += length;
        CHECK(got_size <= server.body_size || server.noise);
    }
    return NET_TIMEOUT;
}

static enum NetResult whole() {
    enum NetResult result = connect();
    if (result == NET_OK) result = tls_send((const uint8_t*) "hello END!", 10);
    if (result == NET_OK) result = read_all();
    return result;
}
static bool is_right() { return got_size == server.body_size && memcmp(got, server.body, got_size) == 0; }

// The pretend network is slow at random, which can end a handshake too early.
#define RETRY(setup, expected) do { \
    enum NetResult result; \
    int tries = 0; \
    do { reset(); setup; result = whole(); } while (result == NET_TIMEOUT && (expected) != NET_TIMEOUT && ++tries < 500); \
    CHECK(result == (expected)); \
} while (0)

int main() {
    for (round_number = 0; round_number < 300; round_number++) {
        srand(round_number);
        RETRY(server.tickets = round_number % 3; server.new_keys = round_number % 5; server.empty = round_number % 2, NET_OK);
        CHECK(is_right() && strcmp(server.name, "example.com") == 0 && strcmp(server.got, "hello END!") == 0);
        CHECK(tls_send((const uint8_t*) "more", 4) == NET_OK); // with the key it asked for
        tls_close();
        CHECK(server.got_goodbye);
        uint32_t length;
        CHECK(tls_receive(now, got, 10, &length) == NET_CLOSED && length == 0 && tls_send(got, 1) == NET_CLOSED);
    }

    // names, and sending more than fits in one record
    static char long_name[300];
    memset(long_name, 'a', 253);
    const char* names[][2] = { { "1.2.3.4", "" }, { "a.b.", "a.b" }, { long_name, long_name } };
    for (int i = 0; i < 3; i++) {
        enum NetResult result;
        do { reset(); result = tls_connect((struct NetAddress) { .bytes = { [15] = 1 } }, 443, 0, names[i][0]); } while (result == NET_TIMEOUT);
        CHECK(result == NET_OK && strcmp(server.name, names[i][1]) == 0);
        static uint8_t big[3000];
        for (int j = 0; j < 3000; j++) big[j] = 'a' + j % 7;
        CHECK(tls_send(big, 3000) == NET_OK && server.got_size == 3000 && memcmp(server.got, big, 3000) == 0);
    }
    CHECK(tls_connect((struct NetAddress) { .bytes = { [15] = 2 } }, 443, 0, "a") == NET_REFUSED);

    // a server that does something wrong
    RETRY(server.wrong_proof = true, NET_NOT_SECURE);
    RETRY(server.zero_key = true, NET_NOT_SECURE);
    RETRY(server.wrong_session = true, NET_NOT_SECURE);
    RETRY(server.wrong_cipher = true, NET_NOT_SECURE);
    RETRY(server.old_version = true, NET_NOT_SECURE);
    RETRY(server.early_data = true, NET_NOT_SECURE);
    RETRY(server.alert = true, NET_NOT_SECURE);
    RETRY(server.half_key_change = true, NET_NOT_SECURE);
    RETRY(server.skip = 8, NET_NOT_SECURE);
    RETRY(server.skip = 11, NET_NOT_SECURE);
    RETRY(server.skip = 15, NET_NOT_SECURE);
    RETRY(server.big_certificate = 65536, NET_OK);
    RETRY(server.big_certificate = 65537, NET_NOT_SECURE);
    RETRY(server.no_goodbye = true, NET_CLOSED); // someone may have cut it off
    CHECK(got_size <= server.body_size);
    uint64_t start = now;
    reset(); server.silent = true; CHECK(whole() == NET_TIMEOUT && now - start <= 16000);

    // Change or cut off everything it sends at any place: always noticed.
    // Exceptions are parts that mean nothing, but those can't change the data.
    int harmless = 0;
    for (round_number = 0; round_number < ROUNDS; round_number++) {
        srand(round_number);
        reset();
        server.body_size = 500;
        long place = round_number < 2000 ? round_number : rand() % 8000;
        if (round_number % 2) server.flip = place; else server.cut = place;
        enum NetResult result = whole();
        CHECK(result != NET_OK || is_right());
        CHECK(memcmp(got, server.body, got_size) == 0);
        harmless += result == NET_OK;
    }
    CHECK(harmless < ROUNDS / 4);

    // A server that sends nonsense, but with the right keys.
    for (round_number = 0; round_number < ROUNDS; round_number++) {
        srand(round_number);
        reset();
        server.body_size = rand() % 2000;
        server.noise = 1 + rand() % 30; server.tickets = rand() % 3; server.new_keys = rand() % 3;
        whole();
        tls_close();
    }
    printf("secure connections: all tests passed\n");
    return 0;
}
