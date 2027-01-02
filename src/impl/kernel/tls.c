#include "tls.h"
#include "bytes.h"
#include "cipher.h"
#include "random.h"
#include "sha256.h"
#include "string.h"
#include "tcp.h"
#include "timer.h"
#include "x25519.h"

#include <stdbool.h>
#include <stddef.h>

// Everything is sent in records: a type, a size and the data. First come
// messages to agree on keys (the handshake), then the real data. The names and
// numbers are from RFC 8446.

#define RECORD_HEADER 5
#define MAX_RECORD 16384
#define MAX_LOCKED_RECORD (MAX_RECORD + 256)
#define SEND_SIZE 1024 // most data in a record we send

#define RECORD_CHANGE 20 // means nothing anymore, but is still sent
#define RECORD_ALERT 21
#define RECORD_HANDSHAKE 22
#define RECORD_DATA 23

#define MESSAGE_CLIENT_HELLO 1
#define MESSAGE_SERVER_HELLO 2
#define MESSAGE_TICKET 4
#define MESSAGE_EXTENSIONS 8
#define MESSAGE_CERTIFICATE 11
#define MESSAGE_CERTIFICATE_PROOF 15
#define MESSAGE_FINISHED 20
#define MESSAGE_NEW_KEY 24

#define EXTENSION_SERVER_NAME 0
#define EXTENSION_GROUPS 10
#define EXTENSION_SIGNATURES 13
#define EXTENSION_VERSIONS 43
#define EXTENSION_KEY 51

#define VERSION_1_2 0x0303 // what old network equipment wants to see
#define VERSION_1_3 0x0304
#define CIPHER_CHACHA20 0x1303
#define GROUP_X25519 0x001D

#define MESSAGE_HEADER 4
#define MAX_MESSAGE 65536
#define MESSAGE_KEEP 1024 // more isn't needed of any message
#define HANDSHAKE_TIMEOUT 15000

// For one direction
struct Keys {
    bool is_on;
    uint8_t secret[SHA256_SIZE]; // the others are made from this
    uint8_t key[CIPHER_KEY_SIZE];
    uint8_t nonce[CIPHER_NONCE_SIZE];
    uint64_t number; // of the next record
};

static struct {
    bool is_ended;
    enum NetResult problem;
    struct Keys send;
    struct Keys receive;
    struct Sha256 messages; // all handshake messages so far
    uint64_t handshake_end; // timeout

    // The record that is arriving
    uint8_t record[RECORD_HEADER + MAX_LOCKED_RECORD];
    uint32_t received;

    // What is left of the last complete one. It points into record.
    uint8_t type;
    const uint8_t* content;
    uint32_t content_left;

    // A message that arrives during the real data
    uint8_t late[MESSAGE_HEADER + 1];
    uint32_t late_received;
} tls;

// ---- Keys ----

// Make a new secret from another one. The label says what it is for.
static void make_secret(const uint8_t secret[SHA256_SIZE], const char* label, const uint8_t* context, uint32_t context_size, uint8_t* result, uint32_t size) {
    uint8_t info[100];
    uint8_t hash[SHA256_SIZE];
    uint32_t label_size = strlen(label);
    uint32_t length = 0;

    set16(info, size);
    info[2] = 6 + label_size;
    memcpy(info + 3, "tls13 ", 6);
    memcpy(info + 9, label, label_size);
    length = 9 + label_size;
    info[length++] = context_size;
    if (context_size > 0) {
        memcpy(info + length, context, context_size);
    }
    length += context_size;
    info[length++] = 1;

    sha256_with_key(secret, SHA256_SIZE, info, length, hash);
    memcpy(result, hash, size);
}

static void use_secret(struct Keys* keys, const uint8_t secret[SHA256_SIZE]) {
    uint8_t new_secret[SHA256_SIZE]; // it may be the old one

    memcpy(new_secret, secret, SHA256_SIZE);
    memcpy(keys->secret, new_secret, SHA256_SIZE);
    make_secret(keys->secret, "key", NULL, 0, keys->key, CIPHER_KEY_SIZE);
    make_secret(keys->secret, "iv", NULL, 0, keys->nonce, CIPHER_NONCE_SIZE);
    keys->number = 0;
    keys->is_on = true;
}

static void use_next_secret(struct Keys* keys) {
    uint8_t secret[SHA256_SIZE];

    make_secret(keys->secret, "traffic upd", NULL, 0, secret, SHA256_SIZE);
    use_secret(keys, secret);
}

// Every record needs another nonce.
static void next_nonce(struct Keys* keys, uint8_t nonce[CIPHER_NONCE_SIZE]) {
    memcpy(nonce, keys->nonce, CIPHER_NONCE_SIZE);
    for (int i = 0; i < 8; i++) {
        nonce[CIPHER_NONCE_SIZE - 1 - i] ^= keys->number >> (8 * i);
    }
    keys->number++;
}

// ---- Records ----

static enum NetResult fail(enum NetResult problem) {
    tls.problem = problem;
    return problem;
}

static enum NetResult send_record(uint8_t type, const uint8_t* data, uint32_t length) {
    static uint8_t record[RECORD_HEADER + SEND_SIZE + 1 + CIPHER_TAG_SIZE];

    memcpy(record + RECORD_HEADER, data, length);
    set16(record + 1, VERSION_1_2);
    if (tls.send.is_on) {
        uint8_t nonce[CIPHER_NONCE_SIZE];

        // the real type is hidden too
        record[RECORD_HEADER + length++] = type;
        record[0] = RECORD_DATA;
        set16(record + 3, length + CIPHER_TAG_SIZE);
        next_nonce(&tls.send, nonce);
        cipher_lock(tls.send.key, nonce, record, RECORD_HEADER, record + RECORD_HEADER, length, record + RECORD_HEADER + length);
        length += CIPHER_TAG_SIZE;
    } else {
        record[0] = type;
        set16(record + 3, length);
    }

    enum NetResult result = tcp_send(record, RECORD_HEADER + length);
    return result == NET_OK ? NET_OK : fail(result);
}

// Receive until there are this many bytes of the record.
static enum NetResult receive_bytes(uint64_t until, uint32_t wanted) {
    while (tls.received < wanted) {
        uint32_t length;
        enum NetResult result = tcp_receive(until, tls.record + tls.received, wanted - tls.received, &length);

        if (result == NET_TIMEOUT) {
            return result; // it can continue later
        }
        if (result != NET_OK) {
            return fail(result);
        }
        if (length == 0) {
            return fail(NET_CLOSED); // a good end is announced, see is_goodbye
        }
        tls.received += length;
    }

    return NET_OK;
}

// Get the next record that means something. Call when content_left is 0.
static enum NetResult receive_record(uint64_t until) {
    while (1) {
        enum NetResult result = receive_bytes(until, RECORD_HEADER);
        if (result != NET_OK) {
            return result;
        }

        uint32_t length = get16(tls.record + 3);
        if (length > (tls.receive.is_on ? MAX_LOCKED_RECORD : MAX_RECORD)) {
            return fail(NET_NOT_SECURE);
        }
        result = receive_bytes(until, RECORD_HEADER + length);
        if (result != NET_OK) {
            return result;
        }

        tls.received = 0;
        tls.type = tls.record[0];
        uint8_t* data = tls.record + RECORD_HEADER;
        if (tls.type == RECORD_CHANGE && tls.handshake_end != 0 && length == 1 && data[0] == 1) {
            continue;
        }

        if (tls.receive.is_on) {
            uint8_t nonce[CIPHER_NONCE_SIZE];

            if (tls.type != RECORD_DATA || length < CIPHER_TAG_SIZE) {
                return fail(NET_NOT_SECURE);
            }
            length -= CIPHER_TAG_SIZE;
            next_nonce(&tls.receive, nonce);
            if (!cipher_unlock(tls.receive.key, nonce, tls.record, RECORD_HEADER, data, length, data + length)) {
                return fail(NET_NOT_SECURE);
            }

            // the real type is at the end, maybe with zeros after it
            while (length > 0 && data[length - 1] == 0) {
                length--;
            }
            if (length == 0 || length - 1 > MAX_RECORD) {
                return fail(NET_NOT_SECURE);
            }
            tls.type = data[--length];
        }

        tls.content = data;
        tls.content_left = length;
        return NET_OK;
    }
}

// ---- Handshake ----

static enum NetResult send_message(uint8_t type, uint8_t* message, uint32_t length) {
    message[0] = type;
    message[1] = 0;
    set16(message + 2, length - MESSAGE_HEADER);
    sha256_add(&tls.messages, message, length);
    return send_record(RECORD_HANDSHAKE, message, length);
}

// Get the next part of the handshake, which may be spread over many records.
static enum NetResult receive_handshake(uint8_t* data, uint32_t length, uint32_t keep) {
    uint32_t position = 0;

    while (position < length) {
        if (tls.content_left == 0) {
            enum NetResult result = receive_record(tls.handshake_end);
            if (result != NET_OK) {
                return result;
            }
            if (tls.type != RECORD_HANDSHAKE || tls.content_left == 0) {
                return fail(NET_NOT_SECURE);
            }
        }

        uint32_t size = length - position < tls.content_left ? length - position : tls.content_left;
        sha256_add(&tls.messages, tls.content, size);
        if (position < keep) {
            memcpy(data + position, tls.content, size < keep - position ? size : keep - position);
        }
        position += size;
        tls.content += size;
        tls.content_left -= size;
    }

    return NET_OK;
}

// Receive a message, which must be of this type. Only the start of a long one
// is kept.
static enum NetResult receive_message(uint8_t type, uint8_t body[MESSAGE_KEEP], uint32_t* length) {
    uint8_t header[MESSAGE_HEADER];

    enum NetResult result = receive_handshake(header, MESSAGE_HEADER, MESSAGE_HEADER);
    if (result != NET_OK) {
        return result;
    }
    *length = get32(header) & 0xFFFFFF;
    if (header[0] != type || *length > MAX_MESSAGE) {
        return fail(NET_NOT_SECURE);
    }
    return receive_handshake(body, *length, MESSAGE_KEEP);
}

static uint32_t start_extension(uint8_t* message, uint32_t position, uint16_t type, uint16_t size) {
    set16(message + position, type);
    set16(message + position + 2, size);
    return position + 4;
}

// Say what we can do, and send our public key.
static enum NetResult send_hello(const char* host, const uint8_t session[32], const uint8_t public_key[X25519_SIZE]) {
    // Servers want a list of signatures, even though we don't check them.
    static const uint16_t signatures[] = { 0x0403, 0x0804, 0x0401, 0x0503, 0x0805, 0x0501, 0x0806, 0x0601, 0x0807 };
    static uint8_t message[600];
    uint32_t host_length = strlen(host);
    uint32_t p = MESSAGE_HEADER;
    bool is_name = false; // or a number like 1.2.3.4

    while (host_length > 0 && host[host_length - 1] == '.') {
        host_length--;
    }
    for (uint32_t i = 0; i < host_length; i++) {
        is_name = is_name || (host[i] != '.' && (host[i] < '0' || host[i] > '9'));
    }
    if (host_length > 253) {
        return fail(NET_BAD_NAME);
    }

    set16(message + p, VERSION_1_2);
    random_bytes(message + p + 2, 32);
    message[p + 34] = 32;
    memcpy(message + p + 35, session, 32);
    set16(message + p + 67, 2); // one cipher
    set16(message + p + 69, CIPHER_CHACHA20);
    message[p + 71] = 1; // one kind of compression: none
    message[p + 72] = 0;
    uint32_t extensions = p + 73;
    p = extensions + 2;

    if (is_name) {
        p = start_extension(message, p, EXTENSION_SERVER_NAME, host_length + 5);
        set16(message + p, host_length + 3);
        message[p + 2] = 0;
        set16(message + p + 3, host_length);
        memcpy(message + p + 5, host, host_length);
        p += host_length + 5;
    }

    p = start_extension(message, p, EXTENSION_GROUPS, 4);
    set16(message + p, 2);
    set16(message + p + 2, GROUP_X25519);
    p += 4;

    p = start_extension(message, p, EXTENSION_SIGNATURES, 2 + sizeof(signatures));
    set16(message + p, sizeof(signatures));
    p += 2;
    for (uint32_t i = 0; i < sizeof(signatures) / 2; i++) {
        set16(message + p, signatures[i]);
        p += 2;
    }

    p = start_extension(message, p, EXTENSION_VERSIONS, 3);
    message[p] = 2;
    set16(message + p + 1, VERSION_1_3);
    p += 3;

    p = start_extension(message, p, EXTENSION_KEY, 6 + X25519_SIZE);
    set16(message + p, 4 + X25519_SIZE);
    set16(message + p + 2, GROUP_X25519);
    set16(message + p + 4, X25519_SIZE);
    memcpy(message + p + 6, public_key, X25519_SIZE);
    p += 6 + X25519_SIZE;

    set16(message + extensions, p - extensions - 2);
    return send_message(MESSAGE_CLIENT_HELLO, message, p);
}

// Check that the server chose what we can do, and get its public key.
static bool read_hello(const uint8_t* body, uint32_t length, const uint8_t session[32], uint8_t their_key[X25519_SIZE]) {
    bool has_version = false;
    bool has_key = false;

    if (length < 72 || length > MESSAGE_KEEP || get16(body) != VERSION_1_2 || body[34] != 32
        || memcmp(body + 35, session, 32) != 0 || get16(body + 67) != CIPHER_CHACHA20 || body[69] != 0
        || get16(body + 70) != length - 72) {
        return false;
    }

    for (uint32_t i = 72; i < length;) {
        if (length - i < 4 || length - i - 4 < get16(body + i + 2)) {
            return false;
        }
        uint16_t type = get16(body + i);
        uint16_t size = get16(body + i + 2);
        const uint8_t* data = body + i + 4;

        if (type == EXTENSION_VERSIONS && size == 2 && !has_version) {
            has_version = get16(data) == VERSION_1_3;
        } else if (type == EXTENSION_KEY && size == 4 + X25519_SIZE && !has_key) {
            has_key = get16(data) == GROUP_X25519 && get16(data + 2) == X25519_SIZE;
            memcpy(their_key, data + 4, X25519_SIZE);
        } else {
            return false; // nothing else is allowed here
        }
        i += 4 + size;
    }

    return has_version && has_key;
}

// Proof that someone has the secret and saw the same messages as we did.
static void make_proof(const uint8_t secret[SHA256_SIZE], const struct Sha256* messages, uint8_t proof[SHA256_SIZE]) {
    uint8_t key[SHA256_SIZE];
    uint8_t hash[SHA256_SIZE];

    make_secret(secret, "finished", NULL, 0, key, SHA256_SIZE);
    sha256_finish(messages, hash);
    sha256_with_key(key, SHA256_SIZE, hash, SHA256_SIZE, proof);
}

static enum NetResult do_handshake(const char* host) {
    static const uint8_t zeros[SHA256_SIZE] = { 0 };
    static uint8_t body[MESSAGE_KEEP];
    uint8_t session[32], private_key[X25519_SIZE], public_key[X25519_SIZE], their_key[X25519_SIZE], shared[X25519_SIZE];
    uint8_t nothing[SHA256_SIZE], hash[SHA256_SIZE], secret[SHA256_SIZE], next[SHA256_SIZE], ours[SHA256_SIZE], theirs[SHA256_SIZE];
    uint32_t length;

    sha256_start(&tls.messages);
    random_bytes(session, sizeof(session));
    random_bytes(private_key, sizeof(private_key));
    x25519_public_key(private_key, public_key);

    enum NetResult result = send_hello(host, session, public_key);
    if (result == NET_OK) {
        result = receive_message(MESSAGE_SERVER_HELLO, body, &length);
    }
    if (result != NET_OK) {
        return result;
    }
    // new keys always start with a new record
    if (!read_hello(body, length, session, their_key) || tls.content_left > 0) {
        return fail(NET_NOT_SECURE);
    }
    x25519_secret(private_key, their_key, shared);
    memset(private_key, 0, sizeof(private_key));
    if (cipher_is_same(shared, zeros, sizeof(shared))) {
        return fail(NET_NOT_SECURE);
    }

    // the keys for the rest of the handshake
    sha256("", 0, nothing);
    sha256_with_key(zeros, SHA256_SIZE, zeros, SHA256_SIZE, secret);
    make_secret(secret, "derived", nothing, SHA256_SIZE, next, SHA256_SIZE);
    sha256_with_key(next, SHA256_SIZE, shared, sizeof(shared), secret);
    memset(shared, 0, sizeof(shared));
    sha256_finish(&tls.messages, hash);
    make_secret(secret, "c hs traffic", hash, SHA256_SIZE, ours, SHA256_SIZE);
    make_secret(secret, "s hs traffic", hash, SHA256_SIZE, theirs, SHA256_SIZE);
    use_secret(&tls.receive, theirs);
    use_secret(&tls.send, ours);

    // Who the server says it is isn't checked, see tls.h.
    static const uint8_t expected[] = { MESSAGE_EXTENSIONS, MESSAGE_CERTIFICATE, MESSAGE_CERTIFICATE_PROOF };
    for (uint32_t i = 0; i < sizeof(expected); i++) {
        result = receive_message(expected[i], body, &length);
        if (result != NET_OK) {
            return result;
        }
    }

    uint8_t proof[SHA256_SIZE];
    make_proof(theirs, &tls.messages, proof);
    result = receive_message(MESSAGE_FINISHED, body, &length);
    if (result != NET_OK) {
        return result;
    }
    if (length != SHA256_SIZE || !cipher_is_same(body, proof, SHA256_SIZE) || tls.content_left > 0) {
        return fail(NET_NOT_SECURE);
    }

    // the keys for the real data
    make_secret(secret, "derived", nothing, SHA256_SIZE, next, SHA256_SIZE);
    sha256_with_key(next, SHA256_SIZE, zeros, SHA256_SIZE, secret);
    sha256_finish(&tls.messages, hash);
    make_secret(secret, "s ap traffic", hash, SHA256_SIZE, theirs, SHA256_SIZE);
    make_proof(ours, &tls.messages, body + MESSAGE_HEADER);
    make_secret(secret, "c ap traffic", hash, SHA256_SIZE, ours, SHA256_SIZE);
    memset(secret, 0, sizeof(secret));

    result = send_message(MESSAGE_FINISHED, body, MESSAGE_HEADER + SHA256_SIZE);
    if (result != NET_OK) {
        return result;
    }
    use_secret(&tls.receive, theirs);
    use_secret(&tls.send, ours);
    return NET_OK;
}

// ---- After the handshake ----

// The server may still send tickets, to connect faster next time (we don't), or
// change its key.
static enum NetResult receive_late_messages() {
    if (tls.content_left == 0) {
        return fail(NET_NOT_SECURE);
    }

    while (tls.content_left > 0) {
        uint8_t byte = *tls.content++;
        tls.content_left--;
        if (tls.late_received < sizeof(tls.late)) {
            tls.late[tls.late_received] = byte;
        }
        tls.late_received++;
        if (tls.late_received < MESSAGE_HEADER) {
            continue;
        }

        uint32_t length = get32(tls.late) & 0xFFFFFF;
        bool is_new_key = tls.late[0] == MESSAGE_NEW_KEY && length == 1;
        if ((!is_new_key && tls.late[0] != MESSAGE_TICKET) || length > MAX_MESSAGE) {
            return fail(NET_NOT_SECURE);
        }
        if (tls.late_received < MESSAGE_HEADER + length) {
            continue;
        }
        tls.late_received = 0;

        if (is_new_key) {
            uint8_t wants_ours = tls.late[MESSAGE_HEADER];

            if (wants_ours > 1 || tls.content_left > 0) {
                return fail(NET_NOT_SECURE);
            }
            use_next_secret(&tls.receive);
            if (wants_ours) {
                static const uint8_t answer[] = { MESSAGE_NEW_KEY, 0, 0, 1, 0 };
                enum NetResult result = send_record(RECORD_HANDSHAKE, answer, sizeof(answer));
                if (result != NET_OK) {
                    return result;
                }
                use_next_secret(&tls.send);
            }
        }
    }

    return NET_OK;
}

// An alert is a level and a reason. Reason 0 is a normal end; all others are
// problems.
static bool is_goodbye() {
    return tls.type == RECORD_ALERT && tls.content_left == 2 && tls.content[1] == 0;
}

// ---- Things to use ----

enum NetResult tls_connect(struct NetAddress address, uint16_t port, uint32_t limit, const char* host) {
    memset(&tls, 0, sizeof(tls));
    enum NetResult result = tcp_connect(address, port, limit);
    if (result != NET_OK) {
        return fail(result);
    }

    tls.handshake_end = timer_ms() + HANDSHAKE_TIMEOUT;
    result = do_handshake(host);
    if (result != NET_OK) {
        return fail(result);
    }
    tls.handshake_end = 0;
    return NET_OK;
}

enum NetResult tls_send(const uint8_t* data, uint32_t length) {
    while (length > 0 && tls.problem == NET_OK) {
        uint32_t size = length < SEND_SIZE ? length : SEND_SIZE;

        send_record(RECORD_DATA, data, size);
        data += size;
        length -= size;
    }

    return tls.problem;
}

enum NetResult tls_receive(uint64_t until, uint8_t* data, uint32_t size, uint32_t* length) {
    *length = 0;

    while (tls.problem == NET_OK && !tls.is_ended) {
        if (tls.content_left > 0) {
            *length = tls.content_left < size ? tls.content_left : size;
            memcpy(data, tls.content, *length);
            tls.content += *length;
            tls.content_left -= *length;
            return NET_OK;
        }

        enum NetResult result = receive_record(until);
        if (result != NET_OK) {
            return result;
        }
        if (tls.type == RECORD_HANDSHAKE) {
            receive_late_messages();
        } else if (is_goodbye()) {
            tls.is_ended = true;
        } else if (tls.type != RECORD_DATA || tls.late_received > 0) {
            fail(NET_NOT_SECURE);
        } else if (tls.content_left == 0 && timer_ms() >= until) {
            return NET_TIMEOUT; // only empty records
        }
    }

    return tls.problem;
}

void tls_close() {
    static const uint8_t goodbye[] = { 1, 0 };

    if (tls.problem == NET_OK && tls.send.is_on) {
        send_record(RECORD_ALERT, goodbye, sizeof(goodbye));
    }
    tcp_close();
    memset(&tls, 0, sizeof(tls)); // forget the keys
    tls.problem = NET_CLOSED;
}
