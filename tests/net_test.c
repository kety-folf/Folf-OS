// Tests for the network code, using a pretend network. Runs on the build
// machine: make test
#include "bytes.h"
#include "connections.h"
#include "firewall.h"
#include "http.h"
#include "net.h"
#include "string.h"
#include "tcp.h"
#include "timer.h"
#include "memory.h"
#include "fat.h"
#include "network_cards.h"
#include "network_setup.h"

#include <sanitizer/asan_interface.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

// The kernel has no use for these, so its string.h leaves them out.
char* strcpy(char* to, const char* from);
char* strstr(const char* text, const char* part);
int strncmp(const char* a, const char* b, size_t size);

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define IP(a, b, c, d) ((uint32_t) (a) << 24 | (b) << 16 | (c) << 8 | (d))
#define OUR_IP IP(192, 168, 5, 77)
#define ROUTER_IP IP(192, 168, 5, 1)
#define SERVER_IP IP(93, 184, 216, 34)

static const uint8_t our_mac[6] = { 0x02, 1, 2, 3, 4, 5 };
static const uint8_t router_mac[6] = { 0x02, 9, 9, 9, 9, 9 };
static const uint8_t everyone[6] = { 255, 255, 255, 255, 255, 255 };

// Most tests here are about IPv4 (see ip6_test.c for the other kind).
static enum NetResult ping4(uint32_t address, uint16_t number, uint32_t* time) { return net_ping(net_v4(address), number, time); }
static enum NetResult find4(const char* name, uint32_t* address) {
    struct NetAddress found = net_v4(0);
    enum NetResult result = net_find_address(name, &found);
    if (result == NET_OK) *address = net_v4_number(found);
    return result;
}
static bool is_server(int place, uint32_t address) {
    struct NetAddress servers[NET_MOST_NAME_SERVERS] = { 0 };
    return net_name_servers(servers) > place && net_v4_number(servers[place]) == address;
}

// ---- Pretend time ----

static uint64_t now = 0;
void random_bytes(uint8_t* data, size_t size) { while (size--) *data++ = rand(); }
uint64_t timer_ms() { return now; }
void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* memory) { free(memory); }
static void web_tick();
void timer_rest() { now++; web_tick(); }

// ---- Pretend network ----

static struct { uint8_t data[2048]; uint32_t length; uint64_t at; } queue[256];
static int queued = 0, taken = 0;
static uint8_t last_sent[2048];
static uint32_t last_length = 0;
static int sent = 0;

// How the network should misbehave
static int lose = 0; // lose this many packets
static int fuzz = 0; // chance out of 100 to damage each answer
static uint32_t our_ip = OUR_IP; // OUR_IP is from DHCP, and someone can choose another one
static uint32_t second_server = 0, dead_server = 0; // for names
static char asked_name[20]; // the one in the DHCP question
static bool no_dhcp, no_arp, nak_once, fake_dns, bad_checksum, unreachable, link_down;
static uint32_t lease = 3600;
static int dns_error = 0;

static uint16_t sum(const uint8_t* data, uint32_t length, uint32_t start) {
    uint32_t total = start;
    for (uint32_t i = 0; i < length; i++) total += i % 2 ? data[i] : data[i] << 8;
    while (total >> 16) total = (total & 0xFFFF) + (total >> 16);
    return ~total;
}

static void arrive(const uint8_t* data, uint32_t length) {
    CHECK(queued < 256);
    memcpy(queue[queued].data, data, length);
    if (rand() % 100 < fuzz) {
        for (int i = rand() % 4; i >= 0; i--) queue[queued].data[rand() % length] = rand() % 3 ? rand() : 255 * (rand() % 2);
        if (rand() % 4 == 0) length = rand() % length + 1;
    }
    queue[queued].length = length;
    queue[queued++].at = now + 5;
}

static void arrive_ip(const uint8_t* to_mac, uint32_t from, uint32_t to, uint8_t protocol, const uint8_t* data, uint32_t length) {
    uint8_t packet[2048] = { 0 };
    memcpy(packet, to_mac, 6); memcpy(packet + 6, router_mac, 6); set16(packet + 12, 0x0800);
    uint8_t* ip = packet + 14;
    ip[0] = 0x45; set16(ip + 2, 20 + length); ip[8] = 64; ip[9] = protocol;
    set32(ip + 12, from); set32(ip + 16, to); set16(ip + 10, sum(ip, 20, 0));
    memcpy(ip + 20, data, length);
    arrive(packet, 34 + length < 60 ? 60 : 34 + length);
}

static void arrive_udp(const uint8_t* to_mac, uint32_t from, uint16_t from_port, uint32_t to, uint16_t port, const uint8_t* data, uint32_t length) {
    uint8_t udp[2048];
    set16(udp, from_port); set16(udp + 2, port); set16(udp + 4, 8 + length); set16(udp + 6, 0);
    memcpy(udp + 8, data, length);
    uint32_t start = 17 + 8 + length + (from >> 16) + (from & 0xFFFF) + (to >> 16) + (to & 0xFFFF);
    set16(udp + 6, sum(udp, 8 + length, start) + (bad_checksum ? 1 : 0));
    arrive_ip(to_mac, from, to, 17, udp, 8 + length);
}

// ---- Pretend web server ----
// Sends "body" for any request. Its own numbers wrap around during the test.

static struct {
    bool is_on, refuse, silent, reset_halfway, no_end;
    int lose, swap, twice; // chances out of 100
    uint32_t limit; // most bytes on their way at once
    const char* forward; // answer the first request with this
    char head[4096];
    uint8_t* body;
    uint32_t body_size;

    int state; // 0 closed, 1 started, 2 sending
    uint16_t port;
    uint32_t their_next, first, confirmed, sent_to, window, repeats;
    uint64_t sent_at;
    char request[4096];
    uint32_t request_size;
    char answer_head[4096];
    uint32_t size; // of the whole answer
    int connections;
    bool got_end, got_reset;
} web;

static bool chance(int percent) { return rand() % 100 < percent; }

static void web_send(uint8_t flags, uint32_t number, uint32_t length) {
    uint8_t packet[1600] = { 0 };
    uint32_t header = flags & 2 ? 32 : 20;
    set16(packet, 80); set16(packet + 2, web.port); set32(packet + 4, number); set32(packet + 8, web.their_next);
    packet[12] = header / 4 << 4; packet[13] = flags; set16(packet + 14, 5000);
    if (flags & 2) { packet[20] = 1; packet[21] = 3; packet[22] = 3; packet[23] = 7; packet[24] = 2; packet[25] = 4; set16(packet + 26, 1000); }
    uint32_t head = strlen(web.answer_head), offset = number - web.first - 1;
    for (uint32_t i = 0; i < length; i++) packet[header + i] = offset + i < head ? (uint8_t) web.answer_head[offset + i] : web.body[offset + i - head];
    length += header;
    set16(packet + 16, sum(packet, length, 6 + length + (SERVER_IP >> 16) + (SERVER_IP & 0xFFFF) + (our_ip >> 16) + (our_ip & 0xFFFF)));
    if (chance(web.lose)) return;
    arrive_ip(our_mac, SERVER_IP, our_ip, 6, packet, length);
    if (chance(web.twice)) arrive_ip(our_mac, SERVER_IP, our_ip, 6, packet, length);
    if (chance(web.swap) && queued - taken >= 2) {
        int other = taken + rand() % (queued - taken);
        uint64_t at = queue[other].at, last = queue[queued - 1].at;
        queue[255] = queue[other]; queue[other] = queue[queued - 1]; queue[queued - 1] = queue[255];
        queue[other].at = at; queue[queued - 1].at = last;
    }
}

static void web_send_more() {
    if (web.silent) return;
    while (web.sent_to - web.confirmed < (web.window < web.limit ? web.window : web.limit) && queued < 200) {
        uint32_t offset = web.sent_to - web.first - 1;
        if (offset > web.size || (offset == web.size && web.no_end)) return;
        if (web.reset_halfway && offset > web.size / 2) { web_send(4 | 16, web.sent_to, 0); web.state = 0; return; }
        uint32_t length = web.size - offset, room = web.window - (web.sent_to - web.confirmed);
        if (length > 1460) length = 1460;
        if (length > room) length = room;
        bool is_last = offset + length == web.size && !web.no_end;
        web_send(is_last ? 16 | 1 : 16, web.sent_to, length);
        web.sent_to += length + is_last;
        web.sent_at = now;
        if (length == 0 && !is_last) return;
    }
}

static void web_tick() {
    if (web.state == 2 && web.confirmed != web.sent_to && now - web.sent_at > 300) { web.sent_to = web.confirmed; web_send_more(); web.sent_at = now; }
    if (web.state == 2 && web.window == 0 && now - web.sent_at > 300) { web_send(16, web.sent_to - 1, 0); web.sent_at = now; }
}

static void web_receive(const uint8_t* packet, uint32_t length) {
    uint8_t flags = packet[13];
    uint32_t number = get32(packet + 4), confirm = get32(packet + 8), header = (packet[12] >> 4) * 4;
    CHECK(length >= 20 && header >= 20 && header <= length && get16(packet) >= 49152);
    if (chance(web.lose)) return;
    if (flags & 2) {
        CHECK(flags == 2 && header == 24 && get32(packet + 20) == 0x020405B4 && length == 24);
        if (!(web.state == 1 && web.port == get16(packet))) { web.connections++; web.first = 0xFFFFFFFF - rand() % 60000; web.request_size = 0; }
        web.port = get16(packet); web.their_next = number + 1; web.state = 1;
        web.confirmed = web.first; web.sent_to = web.first + 1;
        web.got_end = web.got_reset = false;
        if (web.refuse) { web_send(4 | 16, 0, 0); web.state = 0; } else web_send(2 | 16, web.first, 0);
        return;
    }
    if (get16(packet) != web.port) return;
    if (flags & 4) { web.got_reset = true; web.state = 0; return; }
    CHECK(flags & 16);
    if (web.state == 0) return;
    if ((int32_t) (web.sent_to - confirm) < 0 && web.state != 2) { CHECK(fuzz > 0 || web.silent); return; } // after going back, more may be confirmed
    web.window = get16(packet + 14);
    if ((int32_t) (confirm - web.confirmed) > 0) { web.confirmed = confirm; web.repeats = 0; if ((int32_t) (web.sent_to - confirm) < 0) web.sent_to = confirm; }
    else if (length == header && web.confirmed != web.sent_to && ++web.repeats == 3) {
        uint32_t offset = web.confirmed - web.first - 1;
        if (web.state == 2 && offset < web.size) web_send(16, web.confirmed, web.size - offset < 1460 ? web.size - offset : 1460);
    }
    if (length > header && number == web.their_next && web.state == 1) {
        CHECK(length - header <= 1000 && web.request_size + length - header < sizeof(web.request));
        memcpy(web.request + web.request_size, packet + header, length - header);
        web.request_size += length - header; web.their_next += length - header;
        web.request[web.request_size] = 0;
        if (strstr(web.request, "\r\n\r\n")) {
            web.state = 2;
            if (web.forward && web.connections == 1) snprintf(web.answer_head, 4096, "HTTP/1.1 301 Moved\r\nLocation: %s\r\nContent-Length: 0\r\n\r\n", web.forward);
            else strcpy(web.answer_head, web.head);
            web.size = strlen(web.answer_head) + (web.forward && web.connections == 1 ? 0 : web.body_size);
        }
        web_send(16, web.sent_to, 0);
    } else if (length > header) web_send(16, web.sent_to, 0);
    if (flags & 1) { if (number == web.their_next) web.their_next++; web.got_end = true; web_send(16, web.sent_to, 0); return; }
    if (web.state == 2) web_send_more();
}

static void dhcp_server(const uint8_t* message, uint32_t length) {
    uint8_t answer[300] = { 0 };
    CHECK(length >= 300 && message[0] == 1 && get32(message + 236) == 0x63825363);
    CHECK(memcmp(message + 28, our_mac, 6) == 0);
    CHECK(message[240] == 53);
    uint8_t type = message[242];
    CHECK(type == 1 || type == 3);
    asked_name[0] = 0;
    for (const uint8_t* p = message + 243; fuzz == 0 && *p != 255; p += p[1] + 2) {
        CHECK(p + p[1] + 2 < message + length);
        if (*p == 12) { CHECK(p[1] > 0 && p[1] < 16); memcpy(asked_name, p + 2, p[1]); asked_name[p[1]] = 0; }
    }
    if (type == 3) {
        // damage can go unnoticed: a checksum doesn't see every change
        CHECK(message[243] == 50 && (get32(message + 245) == OUR_IP || fuzz > 0));
        CHECK(message[249] == 54 && (get32(message + 251) == ROUTER_IP || fuzz > 0));
    }
    if (no_dhcp) return;
    memcpy(answer, message, 240);
    answer[0] = 2;
    set32(answer + 16, OUR_IP);
    uint8_t* o = answer + 240;
    *o++ = 0; // padding
    *o++ = 53; *o++ = 1; *o++ = type == 1 ? 2 : nak_once ? 6 : 5;
    if (type == 3) nak_once = false;
    *o++ = 54; *o++ = 4; set32(o, ROUTER_IP); o += 4;
    *o++ = 1; *o++ = 4; set32(o, 0xFFFFFF00); o += 4;
    *o++ = 3; *o++ = 8; set32(o, ROUTER_IP); set32(o + 4, 1); o += 8;
    *o++ = 6; *o++ = second_server ? 8 : 4; set32(o, ROUTER_IP); o += 4; if (second_server) { set32(o, second_server); o += 4; }
    *o++ = 51; *o++ = 4; set32(o, lease); o += 4;
    *o++ = 255;
    arrive_udp(everyone, ROUTER_IP, 67, 0xFFFFFFFF, 68, answer, 300);
}

static void dns_server(uint32_t server, uint16_t port, const uint8_t* question, uint32_t length) {
    uint8_t answer[1024];
    if (server == dead_server) return;
    memcpy(answer, question, length);
    CHECK(port >= 49152 && get16(question + 2) == 0x0100 && get16(question + 4) == 1);
    set16(answer + 2, 0x8180 | dns_error);
    set16(answer + 6, dns_error ? 0 : 2);
    for (uint32_t i = 12; i < length - 4; i++) if (answer[i] >= 'a') answer[i] -= 32; // SHOUTING
    uint8_t* a = answer + length;
    if (!dns_error) {
        // first "another name for", then the address
        set16(a, 0xC00C); set16(a + 2, 5); set16(a + 4, 1); set32(a + 6, 60); set16(a + 10, 6);
        memcpy(a + 12, "\3www\xC0\x0C", 6); a += 18;
        set16(a, 0xC00C); set16(a + 2, 1); set16(a + 4, 1); set32(a + 6, 60); set16(a + 10, 4);
        set32(a + 12, SERVER_IP); a += 16;
    }
    uint32_t size = a - answer;
    if (fake_dns) {
        // wrong number, wrong sender and wrong port must all be ignored
        uint8_t fake[1024];
        memcpy(fake, answer, size);
        set32(fake + size - 4, IP(6, 6, 6, 6));
        arrive_udp(our_mac, IP(6, 6, 6, 6), 53, our_ip, port, fake, size);
        arrive_udp(our_mac, server, 54, our_ip, port, fake, size);
        fake[0] ^= 1;
        arrive_udp(our_mac, server, 53, our_ip, port, fake, size);
        fake[0] ^= 1; fake[13] ^= 3; // a different name
        arrive_udp(our_mac, server, 53, our_ip, port, fake, size);
    }
    arrive_udp(our_mac, server, 53, our_ip, port, answer, size);
}

static bool send(struct NetworkCard* own, const uint8_t* data, uint32_t length) {
    CHECK(own != NULL);
    CHECK(length >= 60 && length <= 1514);
    CHECK(memcmp(data + 6, our_mac, 6) == 0);
    if (get16(data + 12) == 0x86DD) return true; // nobody here knows IPv6
    memcpy(last_sent, data, length);
    last_length = length;
    sent++;
    if (lose > 0) { lose--; return true; }

    if (get16(data + 12) == 0x0806) {
        const uint8_t* arp = data + 14;
        if (get16(arp + 6) != 1 || no_arp) return true;
        CHECK(memcmp(data, everyone, 6) == 0 && get32(arp + 14) == our_ip);
        if (get32(arp + 24) != ROUTER_IP && get32(arp + 24) != IP(192, 168, 5, 9)) return true;
        uint8_t reply[60] = { 0 };
        memcpy(reply, our_mac, 6); memcpy(reply + 6, router_mac, 6); memcpy(reply + 12, data + 12, 8);
        set16(reply + 20, 2);
        memcpy(reply + 22, router_mac, 6); set32(reply + 28, get32(arp + 24));
        memcpy(reply + 32, our_mac, 6); set32(reply + 38, our_ip);
        arrive(reply, 60);
        return true;
    }

    const uint8_t* ip = data + 14;
    uint32_t size = get16(ip + 2);
    uint32_t to = get32(ip + 16);
    CHECK(get16(data + 12) == 0x0800 && ip[0] == 0x45 && size + 14 <= length && sum(ip, 20, 0) == 0);
    CHECK(memcmp(data, to == 0xFFFFFFFF ? everyone : router_mac, 6) == 0);
    const uint8_t* body = ip + 20;
    if (ip[9] == 17) {
        CHECK(get16(body + 4) == size - 20);
        uint32_t from = get32(ip + 12);
        CHECK(sum(body, size - 20, 17 + size - 20 + (from >> 16) + (from & 0xFFFF) + (to >> 16) + (to & 0xFFFF)) == 0);
        if (get16(body + 2) == 67) dhcp_server(body + 8, size - 28);
        else if (get16(body + 2) == 53) dns_server(to, get16(body), body + 8, size - 28);
    } else if (ip[9] == 6) {
        uint32_t from = get32(ip + 12);
        CHECK(sum(body, size - 20, 6 + size - 20 + (from >> 16) + (from & 0xFFFF) + (to >> 16) + (to & 0xFFFF)) == 0);
        if (web.is_on && to == SERVER_IP) web_receive(body, size - 20);
    } else if (ip[9] == 1 && body[0] == 8) {
        CHECK(sum(body, size - 20, 0) == 0);
        uint8_t reply[1500] = { 0 };
        if (unreachable) {
            reply[0] = 3; reply[1] = 1;
            memcpy(reply + 8, ip, 28);
            set16(reply + 2, sum(reply, 36, 0));
            arrive_ip(our_mac, ROUTER_IP, our_ip, 1, reply, 36);
        } else {
            memcpy(reply, body, size - 20);
            reply[0] = 0; set16(reply + 2, 0); set16(reply + 2, sum(reply, size - 20, 0));
            arrive_ip(our_mac, to, our_ip, 1, reply, size - 20);
        }
    }
    return true;
}

static uint32_t receive(struct NetworkCard* own, uint8_t data[RECEIVE_SIZE]) {
    (void) own;
    // reading past the end of a packet stops the test
    ASAN_UNPOISON_MEMORY_REGION(data, RECEIVE_SIZE);
    if (taken == queued) { queued = taken = 0; return 0; }
    if (queue[taken].at > now) return 0;
    uint32_t length = queue[taken].length;
    memcpy(data, queue[taken++].data, length);
    ASAN_POISON_MEMORY_REGION(data + length, RECEIVE_SIZE - length);
    return length;
}

static bool has_link(struct NetworkCard* own) { (void) own; return !link_down; }

static struct NetworkCard card = { .name = "Test", .has_link = has_link, .send = send, .receive = receive };

static void reset() {
    memcpy(card.mac, our_mac, 6);
    lose = fuzz = dns_error = queued = taken = sent = 0;
    no_dhcp = no_arp = nak_once = fake_dns = bad_checksum = unreachable = link_down = false;
    lease = 3600;
    memset(&web, 0, sizeof(web));
    now += 1000000;
    second_server = dead_server = 0; our_ip = OUR_IP;
    net_change_setup(&(struct NetSetup) { .computer_name = "folf-os" });
    net_init(&card);
}

// ---- Tests ----

static void test_connect() {
    reset();
    CHECK(net_connect() == NET_OK);
    CHECK(net_settings.address == OUR_IP && net_settings.mask == 0xFFFFFF00);
    CHECK(net_settings.gateway == ROUTER_IP && net_settings.name_server == ROUTER_IP);
    int count = sent;
    CHECK(net_connect() == NET_OK && sent == count); // already connected

    // renew after half the time, keep the address if that fails, then lose it
    now += 1801 * 1000;
    CHECK(net_connect() == NET_OK && sent == count + 2);
    now += 1801 * 1000;
    no_dhcp = true;
    CHECK(net_connect() == NET_OK && net_settings.address == OUR_IP);
    now += 1801 * 1000;
    CHECK(net_connect() == NET_NO_ADDRESS && net_settings.address == 0);

    reset(); lose = 3; CHECK(net_connect() == NET_OK);
    reset(); nak_once = true; CHECK(net_connect() == NET_OK);
    reset(); bad_checksum = true; CHECK(net_connect() == NET_NO_ADDRESS);
    reset(); link_down = true; CHECK(net_connect() == NET_NO_CABLE);
    reset(); lease = 0xFFFFFFFF; CHECK(net_connect() == NET_OK);
    net_init(NULL); CHECK(net_connect() == NET_NO_CARD); net_poll();
}

// ---- Several cards, and what someone has chosen ----

static bool no_link(struct NetworkCard* own) { (void) own; return false; }
static int other_sent = 0;
static bool other_send(struct NetworkCard* own, const uint8_t* data, uint32_t length) { (void) own; (void) data; (void) length; other_sent++; return true; }
static uint32_t other_receive(struct NetworkCard* own, uint8_t data[RECEIVE_SIZE]) { (void) own; (void) data; return 0; }

static void test_cards() {
    static struct NetworkCard others[MOST_NETWORK_CARDS];
    for (int i = 0; i < MOST_NETWORK_CARDS; i++) others[i] = (struct NetworkCard) { .name = "Other", .mac = { 2, 7 }, .has_link = no_link, .send = other_send, .receive = other_receive };
    reset();
    net_init(NULL);
    CHECK(net_card() == NULL && net_add_card(&others[0]) && net_card() == &others[0] && net_connect() == NET_NO_CABLE);
    CHECK(net_add_card(&card) && net_card() == &others[0]);
    CHECK(net_connect() == NET_OK && net_card() == &card && net_settings.address == OUR_IP && other_sent == 0); // the one with a cable
    for (int i = 1; i < MOST_NETWORK_CARDS - 1; i++) CHECK(net_add_card(&others[i]));
    CHECK(!net_add_card(&others[MOST_NETWORK_CARDS - 1]));
    net_forget_card(&others[1]);
    CHECK(net_card() == &card && net_settings.address == OUR_IP);
    net_forget_card(&card); // pulled out
    CHECK(net_card() == &others[0] && net_settings.address == 0 && !net_is_connected());
    uint32_t time;
    CHECK(ping4(SERVER_IP, 1, &time) == NET_NO_ADDRESS);
    net_init(NULL);
    CHECK(net_card() == NULL && ping4(SERVER_IP, 1, &time) != NET_OK && net_connect() == NET_NO_CARD);

    // the cable was out, so it may be another network now
    reset();
    CHECK(net_connect() == NET_OK);
    int count = sent;
    link_down = true; now += 600; net_poll();
    link_down = false; now += 600;
    CHECK(!net_is_connected() && net_connect() == NET_OK && sent > count && net_settings.address == OUR_IP);
}

static void test_setup() {
    uint32_t address = 0, time;
    reset();
    CHECK(net_connect() == NET_OK && strcmp(asked_name, "folf-os") == 0);
    struct NetSetup setup = { .is_manual = true, .address = IP(192, 168, 5, 20), .mask = 0xFFFFFF00, .gateway = ROUTER_IP, .name_servers = { net_v4(IP(1, 1, 1, 1)) }, .computer_name = "den" };
    our_ip = setup.address; no_dhcp = true; // nobody is asked now
    net_change_setup(&setup);
    int count = sent;
    CHECK(!net_is_connected() && net_connect() == NET_OK && sent == count && net_is_connected());
    CHECK(net_settings.address == IP(192, 168, 5, 20) && net_settings.gateway == ROUTER_IP && is_server(0, IP(1, 1, 1, 1)));
    CHECK(ping4(SERVER_IP, 1, &time) == NET_OK && find4("a.com", &address) == NET_OK && address == SERVER_IP);
    now += 400ull * 86400 * 1000; net_poll(); CHECK(net_settings.address == IP(192, 168, 5, 20)); // for as long as we want
    link_down = true; now += 600; net_poll(); link_down = false; CHECK(net_is_connected());

    // automatic, but with other servers for names
    setup = (struct NetSetup) { .name_servers = { net_v4(IP(1, 1, 1, 1)), net_v4(IP(9, 9, 9, 9)) }, .computer_name = "den" };
    our_ip = OUR_IP; no_dhcp = false;
    net_change_setup(&setup);
    CHECK(net_connect() == NET_OK && net_settings.address == OUR_IP && is_server(0, IP(1, 1, 1, 1)) && is_server(1, IP(9, 9, 9, 9)));
    CHECK(strcmp(asked_name, "den") == 0);
    dead_server = IP(1, 1, 1, 1); CHECK(find4("b.com", &address) == NET_OK);
    dead_server = IP(9, 9, 9, 9); CHECK(find4("c.com", &address) == NET_OK);

    // the network can name two as well
    reset(); second_server = IP(9, 9, 9, 9); CHECK(net_connect() == NET_OK && net_settings.name_server == ROUTER_IP && net_settings.other_name_server == second_server);
    dead_server = ROUTER_IP; CHECK(find4("d.com", &address) == NET_OK);
    reset();
}

static uint8_t disk_data[20000 * 512];
static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) { (void) device; memcpy(data, disk_data + sector * 512, 512); return true; }
static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) { (void) device; memcpy(disk_data + sector * 512, data, 512); return true; }
static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }

static void test_setup_file() {
    struct NetSetup setup, normal = { .computer_name = "folf-os" }, fine = { .is_manual = true, .address = IP(10, 0, 0, 5), .mask = 0xFF000000, .gateway = IP(10, 255, 0, 1), .name_servers = { net_v4(IP(1, 1, 1, 1)), net_v4(IP(8, 8, 8, 8)) }, .computer_name = "Fox-2" };
    char text[NETWORK_SETUP_TEXT_SIZE];
#define PROBLEM_OF(change, problem) do { setup = fine; change; CHECK(network_setup_check(&setup) == problem); } while (0)
    PROBLEM_OF((void) 0, SETUP_FINE);
    PROBLEM_OF(setup.address = 0, SETUP_BAD_ADDRESS); PROBLEM_OF(setup.address = IP(127, 0, 0, 1), SETUP_BAD_ADDRESS); PROBLEM_OF(setup.address = IP(224, 0, 0, 1), SETUP_BAD_ADDRESS);
    PROBLEM_OF(setup.address = IP(10, 0, 0, 0), SETUP_BAD_ADDRESS); PROBLEM_OF(setup.address = IP(10, 255, 255, 255), SETUP_BAD_ADDRESS);
    PROBLEM_OF(setup.mask = 0, SETUP_BAD_MASK); PROBLEM_OF(setup.mask = 0xFF00FF00, SETUP_BAD_MASK); PROBLEM_OF(setup.mask = 0xFFFFFFFF, SETUP_BAD_MASK); PROBLEM_OF(setup.mask = 0xFFFFFFFE, SETUP_BAD_MASK);
    PROBLEM_OF(setup.gateway = IP(11, 0, 0, 1), SETUP_BAD_ROUTER); PROBLEM_OF(setup.gateway = setup.address, SETUP_BAD_ROUTER); PROBLEM_OF(setup.gateway = 0, SETUP_FINE);
    PROBLEM_OF(setup.name_servers[0] = net_v4(0), SETUP_BAD_NAME_SERVER); PROBLEM_OF(setup.name_servers[1] = net_v4(IP(255, 1, 1, 1)), SETUP_BAD_NAME_SERVER); PROBLEM_OF(setup.name_servers[1] = net_v4(0), SETUP_FINE);
    const char* bad[] = { "", "-a", "a-", "a b", "a.b", "abcdefghijklmnop" };
    for (int i = 0; i < 6; i++) PROBLEM_OF(memcpy(setup.computer_name, bad[i], strlen(bad[i]) < 16 ? strlen(bad[i]) + 1 : 16), SETUP_BAD_COMPUTER_NAME);

    size_t length = network_setup_write(&fine, text);
    const char* wanted = "name Fox-2\naddress 10.0.0.5\nmask 255.0.0.0\nrouter 10.255.0.1\ndns 1.1.1.1\ndns 8.8.8.8\n";
    CHECK(length == strlen(wanted) && memcmp(text, wanted, length) == 0);
    memset(&setup, 0xAA, sizeof(setup)); network_setup_read(text, length, &setup); CHECK(memcmp(&setup, &fine, sizeof(setup)) == 0);
    network_setup_read("address 1.2.3.4\r\nrouter 1.2.3.1", 32, &setup); CHECK(setup.is_manual && setup.address == IP(1, 2, 3, 4) && setup.mask == 0xFFFFFF00 && setup.gateway == IP(1, 2, 3, 1));
    network_setup_read("address 1.2.3.4\nrouter 9.2.3.1", 31, &setup); CHECK(memcmp(&setup, &normal, sizeof(setup)) == 0);
    for (int i = 0; i < 30000; i++) {
        char noise[NETWORK_SETUP_TEXT_SIZE]; size_t size = rand() % sizeof(noise);
        memcpy(noise, text, length); memset(noise + length, ' ', sizeof(noise) - length);
        for (int j = rand() % 6; j > 0; j--) noise[rand() % sizeof(noise)] = "\n .1a\0\xFF"[rand() % 7];
        char* exact = malloc(size + 1); memcpy(exact, noise, size);
        network_setup_read(exact, size, &setup); CHECK(network_setup_check(&setup) == SETUP_FINE); free(exact);
        size = network_setup_write(&setup, noise); CHECK(size < NETWORK_SETUP_TEXT_SIZE);
    }

    // in portable mode nothing is saved, and otherwise it is there after a restart
    reset();
    CHECK(network_setup_change(&fine) == FAT_OK && net_setup.address == fine.address);
    struct BlockDevice disk = { .name = "disk", .num_sectors = 20000, .read = disk_read, .write = disk_write, .flush = disk_flush };
    struct FatVolume volume;
    CHECK(fat_format(&disk, 0, 20000) && fat_mount(&volume, &disk, 0, 20000) && fat_make_folder(&volume, "/boot") == FAT_OK);
    for (int i = 0; i < 4; i++) {
        reset();
        network_setup_start(&volume);
        CHECK(memcmp(&net_setup, i == 0 || i == 3 ? &normal : &fine, sizeof(normal)) == 0);
        CHECK(network_setup_change(i == 2 ? &normal : &fine) == FAT_OK);
        struct FatEntry entry; CHECK(fat_find(&volume, NETWORK_SETUP_PATH, &entry) == FAT_OK && entry.size == 512);
    }
    reset();
}

static void test_ping() {
    uint32_t time;
    reset();
    CHECK(ping4(SERVER_IP, 1, &time) == NET_NO_ADDRESS);
    CHECK(net_connect() == NET_OK);
    CHECK(ping4(SERVER_IP, 1, &time) == NET_OK && time >= 5 && time < 10);
    CHECK(ping4(IP(192, 168, 5, 9), 2, &time) == NET_OK);
    CHECK(ping4(OUR_IP, 2, &time) == NET_OK);
    lose = 1;
    CHECK(ping4(SERVER_IP, 3, &time) == NET_TIMEOUT);
    CHECK(ping4(SERVER_IP, 4, &time) == NET_OK);
    unreachable = true;
    CHECK(ping4(SERVER_IP, 5, &time) == NET_UNREACHABLE);
    CHECK(ping4(IP(192, 168, 5, 200), 6, &time) == NET_UNREACHABLE); // nobody there
    unreachable = false;
    now += 100000; // the router's card address is forgotten
    lose = 2;
    CHECK(ping4(SERVER_IP, 7, &time) == NET_OK);
    now += 100000;
    no_arp = true;
    CHECK(ping4(SERVER_IP, 8, &time) == NET_UNREACHABLE);
}

static void test_names() {
    uint32_t address = 0;
    char name[400];
    reset();
    CHECK(net_connect() == NET_OK);
    CHECK(find4("8.8.4.4", &address) == NET_OK && address == IP(8, 8, 4, 4));
    CHECK(find4("255.0.10.1", &address) == NET_OK && address == IP(255, 0, 10, 1));
    CHECK(find4("example.com", &address) == NET_OK && address == SERVER_IP);
    fake_dns = true;
    address = 0;
    CHECK(find4("Example.com.", &address) == NET_OK && address == SERVER_IP);
    fake_dns = false;
    lose = 2;
    CHECK(find4("a-b.c1.org", &address) == NET_OK);
    dns_error = 3;
    CHECK(find4("none.example", &address) == NET_NAME_NOT_FOUND);
    dns_error = 2;
    CHECK(find4("broken.example", &address) == NET_TIMEOUT);
    dns_error = 0;

    const char* bad[] = { "", ".", "a..b", ".com", "a b", "http://a.com", "a/b" };
    for (int i = 0; i < 7; i++) CHECK(find4(bad[i], &address) == NET_BAD_NAME);
    memset(name, 'a', sizeof(name));
    name[64] = '\0'; CHECK(find4(name, &address) == NET_BAD_NAME);
    name[63] = '\0'; CHECK(find4(name, &address) == NET_OK);
    for (int i = 0; i < 399; i++) name[i] = i % 50 == 49 ? '.' : 'a';
    name[398] = 'a'; name[399] = '\0'; CHECK(find4(name, &address) == NET_BAD_NAME);
    name[253] = '\0'; CHECK(find4(name, &address) == NET_OK); // the longest allowed
    name[253] = 'a'; name[254] = '\0'; CHECK(find4(name, &address) == NET_BAD_NAME);

    net_settings.name_server = 0;
    CHECK(find4("example.com", &address) == NET_NO_NAME_SERVER);
}

static uint8_t* got;
static uint32_t got_size, want_size;
static uint64_t stop_at;
static bool is_full;
static const char* take(const uint8_t* data, uint32_t length) {
    if (is_full) return "full";
    CHECK(length > 0);
    if (got_size + length > want_size) return "too much";
    memcpy(got + got_size, data, length);
    got_size += length;
    if (rand() % 50 == 0) now += rand() % 100; // a slow disk
    return NULL;
}
static bool should_stop() { return stop_at && now >= stop_at; }
static const struct HttpHandlers handlers = { take, should_stop };

static void web_reset(uint32_t size) {
    static uint8_t body[2000000], space[2000000];
    reset();
    CHECK(net_connect() == NET_OK && size <= sizeof(body));
    for (uint32_t i = 0; i < size; i++) body[i] = rand();
    web.is_on = true; web.limit = 65000; web.body = body; web.body_size = size;
    snprintf(web.head, sizeof(web.head), "HTTP/1.1 200 OK\r\nServer: x\r\ncontent-length:  %u\r\n\r\n", size);
    got = space; got_size = 0; want_size = size; stop_at = 0; is_full = false;
}

static const char* get(const char* text) {
    static struct HttpUrl url;
    const char* problem = http_read_url(text, &url);
    return problem ? problem : http_get(&url, &handlers);
}

static bool is_right() { return got_size == web.body_size && memcmp(got, web.body, got_size) == 0; }
static bool says(const char* problem, const char* part) { return problem && strstr(problem, part); }

static void test_urls() {
    struct HttpUrl url;
    char text[2000];
    CHECK(!http_read_url("http://Example.com", &url) && !strcmp(url.host, "Example.com") && url.port == 80 && !strcmp(url.path, "/"));
    CHECK(!http_read_url("HTTP://a.b:8080/c/d.txt?e=f#g", &url) && url.port == 8080 && !strcmp(url.path, "/c/d.txt?e=f"));
    CHECK(!http_read_url("a.b?x", &url) && !strcmp(url.host, "a.b") && !strcmp(url.path, "/?x"));
    CHECK(!http_read_url("a:65535", &url) && url.port == 65535);
    CHECK(!http_read_url("https://a.b/", &url) && url.is_secure && url.port == 443);
    CHECK(!http_read_url("http://a.b/", &url) && !url.is_secure);
    const char* bad[] = { "", "http://", "/x", "a:", "a:0/", "a:65536/", "a:99999999999/", "a:1x", "ftp://a", "user@host/", "a/b c", "a/b\r\nX: y", "a/\x80", "a_b/" };
    for (int i = 0; i < 14; i++) CHECK(http_read_url(bad[i], &url) != NULL);
    memset(text, 'a', sizeof(text)); text[1999] = 0; CHECK(http_read_url(text, &url) != NULL);
    text[1] = '/'; CHECK(http_read_url(text, &url) != NULL);
    text[1024] = 0; CHECK(http_read_url(text, &url) == NULL && strlen(url.path) == 1023);
}

static void test_download() {
    char big[3000];
    web_reset(500000);
    CHECK(!get("http://example.com/a/b?c") && is_right() && web.got_end && !web.got_reset);
    CHECK(!strcmp(web.request, "GET /a/b?c HTTP/1.1\r\nHost: example.com\r\nUser-Agent: Folf-OS\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n"));
    web_reset(0); CHECK(!get("example.com") && is_right());
    web_reset(1); CHECK(!get("example.com") && is_right());
    // without a length, the end of the connection is the end of the file
    web_reset(3000); strcpy(web.head, "HTTP/1.0 200 OK\r\n\r\n"); CHECK(!get("example.com") && is_right());
    web_reset(3000); web.no_end = true; CHECK(!get("example.com") && is_right() && web.got_reset);
    // requests longer than one packet
    memset(big, 'p', sizeof(big)); memcpy(big, "example.com/", 12); big[1030] = 0;
    web_reset(10); CHECK(!get(big) && is_right() && strlen(web.request) > 1100);

    web_reset(100); web.refuse = true; CHECK(says(get("example.com"), "listening"));
    web_reset(100); web.is_on = false; uint64_t start = now; CHECK(says(get("example.com"), "no answer") && now - start < 20000);
    web_reset(100); web.silent = true; start = now; CHECK(says(get("example.com"), "no answer") && now - start < 20000);
    web_reset(100); web.silent = true; stop_at = now + 2000; CHECK(says(get("example.com"), "stopped") && now - stop_at < 300 && web.got_reset);
    web_reset(100); web.is_on = false; stop_at = now + 500; CHECK(says(get("example.com"), "stopped") && now - stop_at < 300);
    web_reset(100); CHECK(!get("example.com")); // and that is over now
    web_reset(300000); web.reset_halfway = true; CHECK(says(get("example.com"), "lost"));
    web_reset(300000); is_full = true; CHECK(says(get("example.com"), "full") && web.got_reset);
    web_reset(3000); strcpy(web.head, "HTTP/1.1 200 OK\r\nContent-Length: 3001\r\n\r\n"); CHECK(says(get("example.com"), "halfway"));
    web_reset(3000); strcpy(web.head, "HTTP/1.1 200 OK\r\nContent-Length: 2999\r\n\r\n"); CHECK(!get("example.com") && got_size == 2999);
    web_reset(9); strcpy(web.head, "HTTP/1.1 404 Not Found\r\n\r\n"); CHECK(says(get("example.com"), "doesn't have") && got_size == 0);
    web_reset(9); strcpy(web.head, "HTTP/1.1 503 Busy\r\n\r\n"); CHECK(says(get("example.com"), "error 503"));
    web_reset(9); strcpy(web.head, "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\n\r\n"); CHECK(!get("example.com") && is_right());

    const char* bad[] = { "", "\r\n", "SSH-2.0-x\r\n", "HTTP/1.1 2x0 OK\r\n\r\n", "HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n", "HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999\r\n\r\n",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n", "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\n\r\n", "HTTP/1.1 301 Moved\r\n\r\n",
        "HTTP/1.1 200 OK\r\nX: y" };
    for (int i = 0; i < 11; i++) { web_reset(0); strcpy(web.head, bad[i]); CHECK(get("example.com") != NULL && got_size == 0); }

    // forwards
    web_reset(500); web.forward = "/new?x"; CHECK(!get("example.com/old") && is_right() && !strncmp(web.request, "GET /new?x HTTP", 15));
    web_reset(500); web.forward = "http://www.other.org/z"; CHECK(!get("example.com/old") && is_right() && strstr(web.request, "Host: www.other.org\r\n"));
    web_reset(500); web.forward = "https://example.com/"; CHECK(says(get("example.com"), "no answer") && got_size == 0); // only the port for HTTP answers
    web_reset(500); web.forward = "//www.other.org/z"; CHECK(!get("example.com/old") && is_right() && strstr(web.request, "Host: www.other.org\r\n"));
    web_reset(500); web.forward = "///z"; CHECK(get("example.com") != NULL);

    // where it came from in the end, and what it is
    char address[1400];
    web_reset(500); web.forward = "http://www.other.org/z?a"; CHECK(!get("example.com/old")); http_last_address(address, sizeof(address)); CHECK(!strcmp(address, "http://www.other.org/z?a"));
    web_reset(3); strcpy(web.head, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=x\r\n\r\n"); CHECK(!get("example.com") && !strcmp(http_last_type(), "text/html; charset=x"));
    memset(big, 't', 500); memcpy(big, "HTTP/1.1 200 OK\r\nContent-Type: ", 31); strcpy(big + 300, "\r\n\r\n");
    web_reset(3); strcpy(web.head, big); CHECK(!get("example.com") && strlen(http_last_type()) == 99);
    web_reset(0); strcpy(web.head, "HTTP/1.1 302 Loop\r\nLocation: /\r\n\r\n"); CHECK(says(get("example.com"), "somewhere else") && web.connections == 6);
}

static void test_chunks() {
    const char* start = "HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n";
    const char* good[] = { "0\r\n\r\n", "5\r\nhello\r\n0\r\n\r\n", "00A;x=y\r\nhello\r\nabc\r\n1 \r\nd\r\n0\r\nX: y\r\n\r\n" };
    const char* expect[] = { "", "hello", "hello\r\nabcd" };
    for (int i = 0; i < 3; i++) {
        web_reset(0); want_size = 100; snprintf(web.head, sizeof(web.head), "%s%s", start, good[i]);
        CHECK(!get("example.com") && got_size == strlen(expect[i]) && !memcmp(got, expect[i], got_size));
    }
    const char* bad[] = { "", "5\r\nhel", "5\r\nhelloo\r\n0\r\n\r\n", "\r\n", "x\r\n", "-1\r\n", "1234567890\r\nx", "5\r\nhello\r\n" };
    for (int i = 0; i < 8; i++) { web_reset(0); want_size = 100; snprintf(web.head, sizeof(web.head), "%s%s", start, bad[i]); CHECK(get("example.com") != NULL); }
}

// Whatever the network does, a file is either exactly right or reported wrong.
static void test_bad_network() {
    int worked = 0;
    for (int round = 0; round < 1500; round++) {
        srand(round);
        web_reset(rand() % (round % 10 ? 60000 : 400000));
        web.lose = round % 4 * 4; web.swap = round / 4 % 3 * 10; web.twice = round / 12 % 3 * 10;
        if (round % 7 == 0) web.limit = 3000;
        bool worked_now = !get("example.com");
        CHECK(!worked_now || is_right());
        worked += worked_now;
    }
    printf("downloads that worked on bad networks: %d of 1500\n", worked);
    CHECK(worked > 1400);

    // damaged packets, some with a checksum that is right by accident
    int right = 0;
    for (int round = 0; round < 1500; round++) {
        srand(round);
        web_reset(rand() % 30000);
        uint32_t value;
        CHECK(ping4(SERVER_IP, 0, &value) == NET_OK && find4("example.com", &value) == NET_OK);
        fuzz = 5 + round % 20;
        if (!get("93.184.216.34")) right += is_right();
    }
    CHECK(right > 500);
}

// Random packets with the right ports and checksums, near the right numbers.
static void test_tcp_noise() {
    for (int round = 0; round < 3000; round++) {
        srand(round);
        web_reset(20000);
        web.silent = true;
        CHECK(tcp_connect(net_v4(SERVER_IP), 80, 0) == NET_OK);
        for (int i = 0; i < 60; i++) {
            uint8_t packet[1480], data[700];
            uint32_t length = 20 + rand() % (rand() % 3 ? 100 : 1460), read;
            for (uint32_t j = 0; j < length; j++) packet[j] = rand();
            set16(packet, 80); set16(packet + 2, web.port);
            set32(packet + 4, web.first + 1 + rand() % 70000 - 3000);
            set32(packet + 8, web.their_next + rand() % 3 - 1);
            if (rand() % 8) packet[12] = 0x50;
            if (rand() % 4) packet[13] = 16;
            set16(packet + 16, 0);
            set16(packet + 16, sum(packet, length, 6 + length + (SERVER_IP >> 16) + (SERVER_IP & 0xFFFF) + (OUR_IP >> 16) + (OUR_IP & 0xFFFF)));
            arrive_ip(our_mac, SERVER_IP, OUR_IP, 6, packet, length);
            timer_rest();
            enum NetResult result = tcp_receive(now + 6, data, sizeof(data), &read);
            CHECK(read <= sizeof(data));
            if (result == NET_CLOSED) break;
        }
        tcp_close();
    }
}

// Others can ping us and ask for our card address.
static void test_answering() {
    uint8_t icmp[1480] = { 8, 0, 0, 0, 0x12, 0x34, 0, 1, 'h', 'i', '!' };
    uint8_t arp[60] = { 0 };
    reset();
    CHECK(net_connect() == NET_OK);

    set16(icmp + 2, sum(icmp, 11, 0));
    arrive_ip(our_mac, SERVER_IP, OUR_IP, 1, icmp, 11);
    now += 10; sent = 0; net_poll();
    CHECK(sent == 1 && last_sent[34] == 0 && get16(last_sent + 38) == 0x1234 && memcmp(last_sent + 42, "hi!", 3) == 0);
    CHECK(sum(last_sent + 34, 11, 0) == 0 && get32(last_sent + 30) == SERVER_IP);

    set16(icmp + 2, 0); set16(icmp + 2, sum(icmp, 1480, 0));
    arrive_ip(our_mac, SERVER_IP, OUR_IP, 1, icmp, 1480);
    now += 10; net_poll();
    CHECK(sent == 2 && last_length == 1514);

    arrive_ip(everyone, SERVER_IP, 0xFFFFFFFF, 1, icmp, 1480); // to everyone
    arrive_ip(our_mac, SERVER_IP, IP(192, 168, 5, 78), 1, icmp, 1480); // to someone else
    icmp[100] ^= 1;
    arrive_ip(our_mac, SERVER_IP, OUR_IP, 1, icmp, 1480); // damaged
    now += 10; net_poll();
    CHECK(sent == 2);

    memcpy(arp, everyone, 6); memcpy(arp + 6, router_mac, 6); set16(arp + 12, 0x0806);
    set16(arp + 14, 1); set16(arp + 16, 0x0800); arp[18] = 6; arp[19] = 4; set16(arp + 20, 1);
    memcpy(arp + 22, router_mac, 6); set32(arp + 28, ROUTER_IP); set32(arp + 38, OUR_IP);
    arrive(arp, 60);
    now += 10; net_poll();
    CHECK(sent == 3 && get16(last_sent + 20) == 2 && memcmp(last_sent + 22, our_mac, 6) == 0 && get32(last_sent + 28) == OUR_IP);
    set32(arp + 38, OUR_IP + 1);
    arrive(arp, 60);
    now += 10; net_poll();
    CHECK(sent == 3);

    // An answer nobody asked for must not change where packets go.
    uint32_t time;
    CHECK(ping4(SERVER_IP, 1, &time) == NET_OK);
    set16(arp + 20, 2); set32(arp + 38, OUR_IP); arp[22 + 5] = 66;
    memcpy(arp, our_mac, 6);
    arrive(arp, 60);
    now += 10; net_poll();
    CHECK(ping4(SERVER_IP, 2, &time) == NET_OK); // send() checks the card address
}

static void knock(uint32_t from, uint16_t port) { // ask for a connection
    uint8_t tcp[20] = { 0 };
    set16(tcp, 5000); set16(tcp + 2, port); set32(tcp + 4, 77); tcp[12] = 0x50; tcp[13] = 2;
    set16(tcp + 16, sum(tcp, 20, 6 + 20 + (from >> 16) + (from & 0xFFFF) + (OUR_IP >> 16) + (OUR_IP & 0xFFFF)));
    arrive_ip(our_mac, from, OUR_IP, 6, tcp, 20);
    sent = 0; now += 10; net_poll();
}

static void test_firewall() {
    struct Firewall firewall = { .is_on = true, .num_rules = 2 };
    struct FirewallBlocked blocked[FIREWALL_MOST_BLOCKED];
    uint8_t icmp[11] = { 8, 0, 0, 0, 0x12, 0x34, 0, 1, 'h', 'i', '!' };
    uint32_t time, address;
    CHECK(firewall_read_rule("allow tcp 22 from 93.184.216.0/24", &firewall.rules[0]) && firewall_read_rule("block tcp 81", &firewall.rules[1]));
    firewall_use(&firewall);

    // what we start ourselves works: an address, names, pings and downloads
    web_reset(5000); CHECK(net_connect() == NET_OK && net_settings.address == OUR_IP);
    CHECK(find4("example.com", &address) == NET_OK && address == SERVER_IP && ping4(SERVER_IP, 1, &time) == NET_OK);
    CHECK(get("example.com") == NULL && is_right() && firewall_get_blocked(blocked) == 0);
    CHECK(says(get("example.com:81"), "firewall") && firewall_get_blocked(blocked) == 1 && blocked[0].is_outgoing && blocked[0].port == 81);

    // others get no answer at all, not even a refusal
    struct Connection* listener = connection_listen(net_v4(0), NET_BOTH, 80, 2);
    struct Connection* other = connection_listen(net_v4(0), NET_BOTH, 22, 2);
    CHECK(listener && other);
    web.is_on = false;
    knock(SERVER_IP, 80); CHECK(sent == 0 && firewall_get_blocked(blocked) == 2 && blocked[0].port == 80 && !blocked[0].is_outgoing);
    knock(SERVER_IP, 79); CHECK(sent == 0 && firewall_get_blocked(blocked) == 2);
    knock(OUR_IP, 80); knock(IP(127, 0, 0, 1), 80); CHECK(sent == 0 && connection_accept(listener) == NULL); // nobody can pretend to be us
    knock(SERVER_IP, 22); CHECK(sent == 1 && last_sent[34 + 13] == 18);
    knock(ROUTER_IP, 22); CHECK(sent == 0);
    set16(icmp + 2, sum(icmp, 11, 0)); arrive_ip(our_mac, SERVER_IP, OUR_IP, 1, icmp, 11); now += 10; net_poll(); CHECK(sent == 0);
    firewall.answers_ping = true; firewall_use(&firewall);
    arrive_ip(our_mac, SERVER_IP, OUR_IP, 1, icmp, 11); now += 10; net_poll(); CHECK(sent == 1);
    firewall.is_on = false; firewall_use(&firewall);
    knock(SERVER_IP, 80); CHECK(sent == 1 && last_sent[34 + 13] == 18);
    knock(SERVER_IP, 79); CHECK(sent == 1 && last_sent[34 + 13] == 20);
    connection_close(listener); connection_close(other);
}

// Damaged packets may cause errors, but must never crash or hang.
// Each round stands alone, so 4 processes can share them.
static void test_damage(int part) {
    int worked = 0;
    uint32_t value;
    for (int round = part; round < 20000; round += 4) {
        srand(round);
        reset();
        // no answers from others, whose forged addresses would trip send()
        fuzz = 0;
        if (round % 2) fuzz = 60;
        bool connected = net_connect() == NET_OK;
        fuzz = 0;
        if (!connected || net_settings.address != OUR_IP || net_settings.gateway != ROUTER_IP
            || net_settings.name_server != ROUTER_IP || net_settings.mask != 0xFFFFFF00) continue;
        if (ping4(SERVER_IP, 0, &value) != NET_OK) continue; // learn the router's card address
        fuzz = 70;
        worked += find4("example.com", &value) == NET_OK;
        worked += ping4(SERVER_IP, 1, &value) == NET_OK;
    }
    CHECK(worked > 250);
}

// Pure noise, with just enough right to get deep into the code.
static void test_noise() {
    int received_count = 0;
    reset();
    CHECK(net_connect() == NET_OK);
    udp_open(5000, net_v4(0), 6000);
    for (int round = 0; round < 300000; round++) {
        uint8_t data[1600];
        srand(round);
        uint32_t length = 1 + rand() % (round % 10 ? 100 : 1600);
        for (uint32_t i = 0; i < length; i++) data[i] = rand();
        if (length > 34) {
            memcpy(data, our_mac, 6);
            set16(data + 12, 0x0800);
            data[14] = 0x45 + (round % 5 == 0 ? rand() % 11 : 0);
            uint32_t header = (data[14] & 15) * 4;
            if (rand() % 8) set16(data + 16, length - 14 - (rand() % 4 ? 0 : rand() % 20));
            set16(data + 20, 0);
            data[23] = rand() % 2 ? 1 : 17;
            set32(data + 30, OUR_IP);
            if (header >= 20 && header + 14 <= length) { set16(data + 24, 0); set16(data + 24, sum(data + 14, header, 0)); }
            if (header + 14 + 8 < length) {
                uint8_t* body = data + 14 + header;
                if (data[23] == 17) { set16(body, 6000); set16(body + 2, 5000); set16(body + 6, 0); if (rand() % 4) set16(body + 4, rand() % 200); }
                // not a request, as the pretend network would check our reply
                else {
                    uint32_t size = get16(data + 16);
                    body[0] = rand() % 2 ? 3 : 11;
                    set16(body + 2, 0);
                    if (size > header && size <= length - 14) set16(body + 2, sum(body, size - header, 0));
                }
            }
        }
        arrive(data, length);
        now += 6;
        net_poll();
        uint8_t got[UDP_MAX_DATA];
        while (udp_receive(now, got, &length) == NET_OK) { CHECK(length <= 1472); received_count++; }
        if (now >= net_settings.expires_at - 1000) CHECK(net_settings.address == 0 || (net_settings.expires_at = now + 1000000));
    }
    udp_close();
    CHECK(received_count > 10000);
}

// The long ones don't need each other, so they run at the same time.
static void test_long_ones() {
    pid_t children[7];
    fflush(stdout);
    for (int i = 0; i < 7; i++) {
        children[i] = fork();
        CHECK(children[i] >= 0);
        if (children[i] != 0) continue;
        if (i < 4) test_damage(i); else if (i == 4) test_noise(); else if (i == 5) test_bad_network(); else test_tcp_noise();
        fflush(stdout);
        _exit(0);
    }
    for (int i = 0; i < 7; i++) { int status; CHECK(waitpid(children[i], &status, 0) == children[i] && status == 0); }
}

int main() {
    test_connect();
    test_cards();
    test_setup();
    test_setup_file();
    test_ping();
    test_names();
    test_answering();
    test_urls();
    test_download();
    test_chunks();
    test_long_ones();
    test_firewall();
    printf("network: all tests passed\n");
    return 0;
}
