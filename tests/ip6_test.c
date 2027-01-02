// Tests for IPv6, with a pretend router, name server and web server. Runs on the build
// machine: make test
#include "bytes.h"
#include "connections.h"
#include "http.h"
#include "ip6.h"
#include "firewall.h"
#include "net.h"
#include "network_cards.h"
#include "network_setup.h"
#include "string.h"
#include "tcp.h"
#include "timer.h"
#include "udp.h"

#include <sanitizer/asan_interface.h>
#include <stdio.h>
#include <stdlib.h>

char* strstr(const char* text, const char* part);

// Its header has names that are used here too.
const char* inet_ntop(int family, const void* address, char* text, uint32_t size);
int inet_pton(int family, const char* text, void* address);
#define AF_INET6 10
#define INET6_ADDRSTRLEN 46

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
#define HOUR (3600ull * 1000)

static const uint8_t our_mac[6] = { 0x02, 1, 2, 3, 4, 5 };
static const uint8_t router_mac[6] = { 0x02, 9, 9, 9, 9, 9 };
static const uint8_t everyone[6] = { 255, 255, 255, 255, 255, 255 };
static uint64_t now = 1;

void random_bytes(uint8_t* data, size_t size) { while (size--) *data++ = rand(); }
uint64_t timer_ms() { return now; }
void timer_rest() { now++; }
void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* memory) { free(memory); }

static struct NetAddress A(const char* text) { struct NetAddress a; CHECK(net_read_address(text, &a)); return a; }
#define SAME(a, text) net_is_same(a, A(text))

// ---- Pretend network ----

static struct { uint8_t data[2048]; uint32_t length; uint64_t at; } queue[256];
static int queued = 0, taken = 0;

static bool has_ip4, has_router, has_dns6, has_web6, link_down, dns_has_a, dns_has_aaaa, is_web6_unreachable, is_taken, is_fuzzing;
static uint32_t lifetime, best_lifetime, router_lifetime; // what the router says
static const char* network; // and this
static int count6, asks, questions, reports, checks, aaaa_questions, web4, web6, biggest;
static uint8_t last[2048]; // ICMPv6, TCP or UDP that we got
static uint32_t last_length;
static struct NetAddress last_from, last_to;

static uint32_t add(uint32_t total, const uint8_t* data, uint32_t length) {
    for (uint32_t i = 0; i < length; i++) total += i % 2 ? data[i] : data[i] << 8;
    return total;
}
static uint16_t finish(uint32_t total) { while (total >> 16) total = (total & 0xFFFF) + (total >> 16); return ~total; }

static void arrive(const uint8_t* data, uint32_t length) {
    if (queued == 256) return;
    memcpy(queue[queued].data, data, length);
    queue[queued].length = length;
    queue[queued++].at = now + 5;
}

static uint16_t sum6(struct NetAddress from, struct NetAddress to, uint8_t kind, const uint8_t* data, uint32_t length) {
    return finish(add(add(add(kind + length, from.bytes, 16), to.bytes, 16), data, length));
}

static uint8_t hop_limit = 255;
static void arrive6(struct NetAddress from, struct NetAddress to, uint8_t kind, uint8_t* data, uint32_t length, int checksum_place) {
    uint8_t packet[2048] = { 0 };
    set16(data + checksum_place, 0); set16(data + checksum_place, sum6(from, to, kind, data, length));
    memcpy(packet, our_mac, 6);
    if (to.bytes[0] == 0xFF) { packet[0] = packet[1] = 0x33; memcpy(packet + 2, to.bytes + 12, 4); }
    memcpy(packet + 6, router_mac, 6); set16(packet + 12, 0x86DD);
    packet[14] = 0x60; set16(packet + 18, length); packet[20] = kind; packet[21] = hop_limit;
    memcpy(packet + 22, from.bytes, 16); memcpy(packet + 38, to.bytes, 16); memcpy(packet + 54, data, length);
    arrive(packet, 54 + length < 60 ? 60 : 54 + length);
}

static uint32_t make_advert(uint8_t* data) {
    memset(data, 0, 200);
    data[0] = 134; data[4] = 64; set16(data + 6, router_lifetime);
    uint8_t* o = data + 16;
    o[0] = 1; o[1] = 1; memcpy(o + 2, router_mac, 6); o += 8;
    o[0] = 5; o[1] = 1; set32(o + 4, 1480); o += 8;
    o[0] = 200; o[1] = 2; o += 16; // something new
    o[0] = 3; o[1] = 4; o[2] = 64; o[3] = 0xC0; set32(o + 4, lifetime); set32(o + 8, best_lifetime); struct NetAddress n = A(network); memcpy(o + 16, n.bytes, 16); o += 32;
    if (has_dns6) { o[0] = 25; o[1] = 3; set32(o + 4, 1800); n = A("2001:db8:1::53"); memcpy(o + 8, n.bytes, 16); o += 24; }
    return o - data;
}
static void advertise() { uint8_t data[200]; uint32_t length = make_advert(data); arrive6(A("fe80::1"), A("ff02::1"), 58, data, length, 2); }

static uint32_t dns_answer(const uint8_t* question, uint32_t length, uint8_t* answer) {
    bool is_six = get16(question + length - 4) == 28, has = is_six ? dns_has_aaaa : dns_has_a;
    aaaa_questions += is_six;
    CHECK(is_six || get16(question + length - 4) == 1);
    memcpy(answer, question, length); set16(answer + 2, 0x8180); set16(answer + 6, has);
    uint8_t* a = answer + length;
    if (!has) return length;
    set16(a, 0xC00C); set16(a + 2, is_six ? 28 : 1); set16(a + 4, 1); set32(a + 6, 60); set16(a + 10, is_six ? 16 : 4);
    if (is_six) { struct NetAddress s = A("2001:db8:9::80"); memcpy(a + 12, s.bytes, 16); } else set32(a + 12, SERVER_IP);
    return length + 12 + (is_six ? 16 : 4);
}

// Answers everything with the same small page, without losing anything.
static uint32_t web_answer(const uint8_t* tcp, uint32_t length, uint8_t* answer, bool is_six) {
    static const char page[] = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
    uint32_t header = (tcp[12] >> 4) * 4, size = length - header, text = 0;
    memset(answer, 0, 24);
    set16(answer, get16(tcp + 2)); set16(answer + 2, get16(tcp)); answer[12] = 0x50; answer[13] = 16; set16(answer + 14, 60000);
    set32(answer + 4, get32(tcp + 8)); set32(answer + 8, get32(tcp + 4) + size + (tcp[13] & 1));
    if (tcp[13] & 4) return 0;
    if (tcp[13] & 2) {
        CHECK(header == 24 && get16(tcp + 22) == (is_six ? 1440 : 1460));
        if (is_six) web6++; else web4++;
        answer[13] = 18; answer[12] = 0x60; set32(answer + 4, 1000); set32(answer + 8, get32(tcp + 4) + 1); answer[20] = 2; answer[21] = 4; set16(answer + 22, 1460);
        return 24;
    }
    if (size > 0) { text = sizeof(page) - 1; memcpy(answer + 20, page, text); answer[13] |= 1; }
    else if (!(tcp[13] & 1)) return 0;
    return 20 + text;
}

static void receive_ip4(const uint8_t* ip) {
    uint8_t packet[1600] = { 0 }, *o;
    const uint8_t* body = ip + 20;
    uint32_t size = get16(ip + 2) - 20, length = 0;
    if (!has_ip4) return;
    uint8_t* p = packet + 34;
    if (ip[9] == 17) {
        set16(p, get16(body + 2)); set16(p + 2, get16(body));
        if (get16(body + 2) == 67) {
            memcpy(p + 8, body + 8, 240); p[8] = 2; set32(p + 24, OUR_IP); o = p + 248;
            *o++ = 53; *o++ = 1; *o++ = body[8 + 242] == 1 ? 2 : 5;
            *o++ = 1; *o++ = 4; set32(o, 0xFFFFFF00); o += 4; *o++ = 3; *o++ = 4; set32(o, ROUTER_IP); o += 4; *o++ = 6; *o++ = 4; set32(o, ROUTER_IP); o += 4; *o++ = 51; *o++ = 4; set32(o, 1000000); o += 4; *o++ = 255;
            length = 320;
        } else if (get16(body + 2) == 53) length = 8 + dns_answer(body + 8, size - 8, p + 8);
        set16(p + 4, length);
    } else if (ip[9] == 6) length = web_answer(body, size, p, false);
    if (length == 0) return;
    memcpy(packet, get16(body + 2) == 67 ? everyone : our_mac, 6); memcpy(packet + 6, router_mac, 6); set16(packet + 12, 0x0800);
    uint32_t to = get16(body + 2) == 67 ? 0xFFFFFFFF : OUR_IP, from = get16(body + 2) == 67 ? ROUTER_IP : get32(ip + 16);
    packet[14] = 0x45; set16(packet + 16, 20 + length); packet[22] = 64; packet[23] = ip[9]; set32(packet + 26, from); set32(packet + 30, to); set16(packet + 24, finish(add(0, packet + 14, 20)));
    if (ip[9] == 6) set16(p + 16, finish(add(6 + length, packet + 26, 8 + length)));
    arrive(packet, 34 + length);
}

static bool is_ours(struct NetAddress a) { return SAME(a, "fe80::1") || SAME(a, "2001:db8:1::99") || SAME(a, "2001:db8:1::53") || SAME(a, "fd00:5::1") || SAME(a, "fe80::99"); } // the pretend computers nearby

static void receive_ip6(const uint8_t* frame, uint32_t frame_length) {
    const uint8_t* ip = frame + 14;
    uint32_t length = get16(ip + 4);
    struct NetAddress from, to;
    uint8_t kind = ip[6], answer[1600] = { 0 };
    const uint8_t* body = ip + 40;
    memcpy(from.bytes, ip + 8, 16); memcpy(to.bytes, ip + 24, 16);
    count6++;
    CHECK(length + 54 <= frame_length && get32(ip) == 0x60000000 && !net_is_v4(from) && !net_is_v4(to) && !net_is_loop(to) && !net_is_loop(from) && !net_is_multicast(from));
    bool is_far = to.bytes[0] != 0xFF && !is_ours(to) && !(to.bytes[0] == 0xFE || net_is_in_network(to, A("2001:db8:1::"), 64));
    if (is_far) CHECK(length + 40 <= 1280);
    if (to.bytes[0] == 0xFF) CHECK(frame[0] == 0x33 && frame[1] == 0x33 && memcmp(frame + 2, to.bytes + 12, 4) == 0);
    else CHECK(memcmp(frame, router_mac, 6) == 0);
    if ((int) length + 40 > biggest) biggest = length + 40;

    if (kind == 0) { // only for the groups
        CHECK(body[0] == 58 && body[1] == 0 && get32(body + 2) == 0x05020000 && ip[7] == 1 && SAME(to, "ff02::16"));
        body += 8; length -= 8;
        CHECK(body[0] == 143 && length == 8 + 20u * get16(body + 6) && get16(body + 6) > 0 && (net_is_none(from) || net_is_link_local(from)) && sum6(from, to, 58, body, length) == 0);
        for (uint32_t i = 8; i < length; i += 20) CHECK((body[i] == 2 || body[i] == 4) && get32(body + i + 4) == 0xFF020000 && get32(body + i + 8) == 0 && get32(body + i + 12) == 1 && body[i + 16] == 0xFF);
        reports++;
        return;
    }
    CHECK(sum6(from, to, kind, body, length) == 0);
    memcpy(last, body, length); last_length = length; last_from = from; last_to = to;
    if (kind == 58 && body[0] == 133) {
        CHECK(ip[7] == 255 && SAME(to, "ff02::2") && length == (net_is_none(from) ? 8u : 16u));
        if (length == 16) CHECK(body[8] == 1 && body[9] == 1 && memcmp(body + 10, our_mac, 6) == 0);
        asks++;
        if (has_router) advertise();
    } else if (kind == 58 && body[0] == 135) {
        struct NetAddress target; memcpy(target.bytes, body + 8, 16);
        CHECK(ip[7] == 255 && length == (net_is_none(from) ? 24u : 32u) && get32(to.bytes) == 0xFF020000 && memcmp(to.bytes + 13, target.bytes + 13, 3) == 0 && to.bytes[11] == 1 && to.bytes[12] == 0xFF);
        if (net_is_none(from)) checks++; else { questions++; CHECK(memcmp(body + 26, our_mac, 6) == 0); }
        if (net_is_none(from) ? !is_taken : !is_ours(target)) return;
        is_taken = false;
        answer[0] = 136; answer[4] = net_is_none(from) ? 0x20 : 0x60; memcpy(answer + 8, target.bytes, 16); answer[24] = 2; answer[25] = 1; memcpy(answer + 26, router_mac, 6);
        arrive6(target, net_is_none(from) ? A("ff02::1") : from, 58, answer, 32, 2);
    } else if (kind == 58 && body[0] == 128) {
        if (SAME(to, "2001:db8:66::1")) {
            answer[0] = 1; memcpy(answer + 8, ip, 40 + length); arrive6(A("fe80::1"), from, 58, answer, 48 + length, 2);
        } else if (!SAME(to, "2001:db8:66::2")) { memcpy(answer, body, length); answer[0] = 129; arrive6(to, from, 58, answer, length, 2); }
    } else if (kind == 17 && get16(body + 2) == 53 && has_dns6) {
        CHECK(SAME(to, "2001:db8:1::53"));
        uint32_t size = 8 + dns_answer(body + 8, length - 8, answer + 8);
        set16(answer, 53); set16(answer + 2, get16(body)); set16(answer + 4, size);
        arrive6(to, from, 17, answer, size, 6);
    } else if (kind == 6 && SAME(to, "2001:db8:9::80")) {
        if (is_web6_unreachable) {
            answer[0] = 1; memcpy(answer + 8, ip, 40 + length); arrive6(A("fe80::1"), from, 58, answer, 48 + length, 2);
        } else if (has_web6) { uint32_t size = web_answer(body, length, answer, true); if (size) arrive6(to, from, 6, answer, size, 16); }
    }
}

static bool send(struct NetworkCard* own, const uint8_t* data, uint32_t length) {
    (void) own;
    CHECK(length >= 60 && length <= 1514 && memcmp(data + 6, our_mac, 6) == 0);
    if (is_fuzzing) return true;
    if (get16(data + 12) == 0x0806) {
        uint8_t reply[60] = { 0 };
        if (!has_ip4 || get32(data + 38) != ROUTER_IP) return true;
        memcpy(reply, our_mac, 6); memcpy(reply + 6, router_mac, 6); memcpy(reply + 12, data + 12, 8); set16(reply + 20, 2);
        memcpy(reply + 22, router_mac, 6); set32(reply + 28, ROUTER_IP); memcpy(reply + 32, our_mac, 6); set32(reply + 38, OUR_IP);
        arrive(reply, 60);
    } else if (get16(data + 12) == 0x0800) receive_ip4(data + 14);
    else { CHECK(get16(data + 12) == 0x86DD); receive_ip6(data, length); }
    return true;
}

static uint32_t receive(struct NetworkCard* own, uint8_t data[RECEIVE_SIZE]) {
    (void) own;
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
    queued = taken = 0;
    has_ip4 = has_router = has_dns6 = has_web6 = dns_has_a = dns_has_aaaa = true;
    link_down = is_web6_unreachable = is_taken = is_fuzzing = false;
    lifetime = 86400; best_lifetime = 14400; router_lifetime = 1800; network = "2001:db8:1::"; hop_limit = 255;
    count6 = asks = questions = reports = checks = aaaa_questions = web4 = web6 = biggest = 0;
    now += 1000000;
    net_change_setup(&(struct NetSetup) { .computer_name = "folf-os" });
    net_init(&card);
}
static void wait(uint64_t time) { for (uint64_t end = now + time; now < end; now++) net_poll(); }
static struct Ip6Details details() { struct Ip6Details d; ip6_get_details(&d); return d; }

// ---- Tests ----

static void test_text() {
    // the C library must agree about every address
    for (int i = 0; i < 300000; i++) {
        struct NetAddress a, b; uint8_t theirs[16]; char text[NET_ADDRESS_TEXT_SIZE], other[INET6_ADDRSTRLEN];
        for (int j = 0; j < 16; j += 2) set16(a.bytes + j, rand() % 2 ? 0 : rand() % 3 ? rand() : rand() % 16);
        if (get32(a.bytes) == 0 && get32(a.bytes + 4) == 0 && get32(a.bytes + 8) == 0) a.bytes[0] = 1; // it writes those like IPv4
        net_write_address(a, text); inet_ntop(AF_INET6, a.bytes, other, sizeof(other));
        CHECK(strcmp(text, other) == 0 && net_read_address(text, &b) && net_is_same(a, b));
        // and about damaged ones
        size_t length = strlen(text);
        for (int j = rand() % 3; j >= 0; j--) text[rand() % length] = "0123456789abcdefABCDEF::::..g "[rand() % 30];
        bool is_good = net_read_address(text, &b), is_old = net_read_v4(text, &(uint32_t) { 0 });
        if (!is_old && is_good != (inet_pton(AF_INET6, text, theirs) == 1)) { printf("%s\n", text); CHECK(false); }
        if (!is_old && is_good) CHECK(memcmp(b.bytes, theirs, 16) == 0);
    }
    struct NetAddress a; char text[NET_ADDRESS_TEXT_SIZE];
    CHECK(net_v4_number(A("::ffff:1.2.3.4")) == IP(1, 2, 3, 4) && net_v4_number(A("1.2.3.4")) == IP(1, 2, 3, 4) && SAME(A("[::1]"), "::1"));
    CHECK(!net_read_address("[::1", &a) && !net_read_address("::1]", &a) && !net_read_address("[1.2.3.4]", &a) && !net_read_address("", &a) && !net_read_address("1.2.3", &a));
    net_write_address(net_v4(IP(10, 0, 255, 100)), text); CHECK(strcmp(text, "10.0.255.100") == 0);
    CHECK(net_is_none(net_v4(0)) && net_is_link_local(A("febf::1")) && !net_is_link_local(A("fec0::1")) && net_is_loop(A("127.9.9.9")) && net_is_loop(A("::1")) && !net_is_loop(A("::2")));
}

static void test_start() {
    uint32_t time;
    reset();
    uint64_t start = now;
    CHECK(net_connect() == NET_OK && now - start < 50); // IPv4 doesn't wait for IPv6
    net_wait_for_ip6();
    CHECK(now - start < 1100);
    struct Ip6Details d = details();
    CHECK(net_is_link_local(d.local) && net_is_in_network(d.address, A("2001:db8:1::"), 64) && d.bits == 64 && SAME(d.router, "fe80::1") && SAME(d.name_servers[0], "2001:db8:1::53") && net_is_none(d.name_servers[1]) && !d.is_taken);
    CHECK(asks == 1 && checks == 2 && reports == 2 && ip6_has_address() && ip6_has_router());
    CHECK(memcmp(d.address.bytes + 8, d.local.bytes + 8, 8) != 0 && memcmp(d.address.bytes + 13, our_mac + 3, 3) != 0);
    struct NetAddress servers[NET_MOST_NAME_SERVERS];
    CHECK(net_name_servers(servers) == 2 && net_v4_number(servers[0]) == ROUTER_IP && SAME(servers[1], "2001:db8:1::53"));
    wait(20000); CHECK(asks == 1);
    CHECK(net_ping(A("2001:db8:1::99"), 1, &time) == NET_OK && SAME(last_to, "2001:db8:1::99") && net_is_same(last_from, d.address));
    CHECK(net_ping(A("2001:4860::1"), 1, &time) == NET_OK && net_ping(A("fe80::99"), 1, &time) == NET_OK && net_is_same(last_from, d.local));
    CHECK(questions == 3 && net_ping(d.address, 1, &time) == NET_OK && net_ping(A("::1"), 1, &time) == NET_OK && questions == 3);
    start = now; CHECK(net_ping(A("2001:db8:1::98"), 1, &time) == NET_UNREACHABLE && now - start < 3100);
    CHECK(net_ping(A("2001:db8:66::1"), 1, &time) == NET_UNREACHABLE && net_ping(A("2001:db8:66::2"), 1, &time) == NET_TIMEOUT);

    // the same address each time in the same network, and another one elsewhere
    struct NetAddress old = d.address;
    reset(); CHECK(net_connect() == NET_OK); net_wait_for_ip6(); CHECK(net_is_same(details().address, old));
    link_down = true; wait(600); CHECK(net_is_none(details().local) && !ip6_has_address());
    link_down = false; network = "2001:db8:2::"; wait(2000); // it comes back without being asked for
    CHECK(net_is_in_network(details().address, A("2001:db8:2::"), 64) && memcmp(details().address.bytes + 8, old.bytes + 8, 8) != 0);
}

// Most people still have this.
static void test_only_ip4() {
    struct NetAddress found; uint32_t time;
    reset(); has_router = false;
    uint64_t start = now;
    CHECK(net_connect() == NET_OK && net_find_address("a.com", &found) == NET_OK && now - start < 100 && net_v4_number(found) == SERVER_IP);
    net_wait_for_ip6(); CHECK(now - start < 1600);
    wait(60000); CHECK(count6 <= 6 && asks == 3);
    start = now; net_wait_for_ip6(); CHECK(net_find_address("a.com", &found) == NET_OK && now - start < 50 && aaaa_questions == 0);
    dns_has_a = false; start = now; CHECK(net_find_address("a.com", &found) == NET_NAME_NOT_FOUND && now - start < 50);
    CHECK(net_prepare(A("2001:db8:9::80")) == NET_UNREACHABLE && net_ping(A("2001:db8:9::80"), 1, &time) == NET_UNREACHABLE && now - start < 50);
    CHECK(net_prepare(A("fe80::99")) == NET_OK && net_ping(A("fe80::99"), 1, &time) == NET_OK);
}

static void test_only_ip6() {
    struct NetAddress found[2]; int count; uint32_t time;
    reset(); has_ip4 = false;
    uint64_t start = now;
    CHECK(net_connect() == NET_OK && now - start < 4200 && net_is_connected());
    start = now; CHECK(net_connect() == NET_OK && net_find_addresses("a.com", found, &count) == NET_OK && count == 1 && SAME(found[0], "2001:db8:9::80") && now - start < 100);
    CHECK(net_ping(found[0], 1, &time) == NET_OK && net_ping(net_v4(SERVER_IP), 1, &time) == NET_NO_ADDRESS);
    now += 11 * 60 * 1000; CHECK(!net_is_connected()); has_ip4 = true; CHECK(net_connect() == NET_OK && net_settings.address == OUR_IP);
    reset(); has_ip4 = has_router = false; CHECK(net_connect() == NET_NO_ADDRESS && net_is_link_local(details().local));
}

static void test_taken() {
    reset(); is_taken = true; CHECK(net_connect() == NET_OK); net_wait_for_ip6();
    CHECK(net_is_link_local(details().local) && ip6_has_address() && checks == 3);
    // someone else who starts at the same moment with the same address
    reset(); net_connect();
    uint8_t data[24] = { 135 }; struct NetAddress first = last_to; memcpy(data + 8, last + 8, 16); memcpy(first.bytes, last + 8, 16);
    arrive6(net_v4(0), A("ff02::1"), 58, data, 24, 2); wait(1500);
    CHECK(checks >= 3 && !net_is_same(details().local, first) && !net_is_same(details().address, first));
    // one that someone chose can't be changed
    reset(); struct NetSetup setup = { .computer_name = "a", .ip6_mode = IP6_MANUAL, .ip6_address = A("2001:db8:1::5"), .ip6_bits = 64 };
    net_change_setup(&setup); net_connect(); for (int i = 0; i < 50; i++) { if (i == 10) { uint8_t a[32] = { 136, 0, 0, 0, 0x20 }; memcpy(a + 8, setup.ip6_address.bytes, 16); a[24] = 2; a[25] = 1; arrive6(setup.ip6_address, A("ff02::1"), 58, a, 32, 2); } wait(1); }
    wait(2000); CHECK(details().is_taken && !ip6_has_address() && net_is_link_local(details().local));
}

static void test_manual() {
    uint32_t time; struct NetAddress found;
    reset(); struct NetSetup setup = { .computer_name = "a", .ip6_mode = IP6_MANUAL, .ip6_address = A("2001:db8:1::5"), .ip6_bits = 64, .ip6_router = A("fe80::1"), .name_servers = { A("2001:db8:1::53") } };
    CHECK(network_setup_check(&setup) == SETUP_FINE);
    net_change_setup(&setup); CHECK(net_connect() == NET_OK); net_wait_for_ip6(); advertise(); wait(3000);
    CHECK(asks == 0 && SAME(details().address, "2001:db8:1::5") && SAME(details().router, "fe80::1") && net_is_none(details().name_servers[0]));
    CHECK(net_ping(A("2001:db8:9::1"), 1, &time) == NET_OK && SAME(last_from, "2001:db8:1::5") && net_find_address("b.org", &found) == NET_OK);
    now += 1000 * HOUR; wait(10); CHECK(ip6_has_address());
    // off is off
    reset(); setup = (struct NetSetup) { .computer_name = "a", .ip6_mode = IP6_OFF }; net_change_setup(&setup);
    CHECK(net_connect() == NET_OK); uint64_t start = now; net_wait_for_ip6(); CHECK(now == start); advertise(); wait(5000);
    CHECK(count6 == 0 && net_is_none(details().local) && net_ping(A("fe80::99"), 1, &time) == NET_UNREACHABLE && net_ping(A("::1"), 1, &time) == NET_OK);
}

static void test_setup_text() {
    struct NetSetup setup, other; char text[NETWORK_SETUP_TEXT_SIZE];
    const char* good[] = { "ipv6 off", "ipv6 2001:db8::5/56\nrouter6 fe80::1", "ipv6 2001:db8::5", "ipv6 fd00::1/128\ndns fd00::2\ndns 1.1.1.1", "ipv6 auto\ndns 2001:db8::53" };
    for (int i = 0; i < 5; i++) {
        network_setup_read(good[i], strlen(good[i]), &setup);
        CHECK(setup.ip6_mode == (uint32_t) (i == 0 ? IP6_OFF : i == 4 ? IP6_AUTOMATIC : IP6_MANUAL) && setup.ip6_bits == (uint32_t) (i == 1 ? 56 : i == 2 ? 64 : i == 3 ? 128 : 0));
        size_t length = network_setup_write(&setup, text);
        CHECK(length < sizeof(text)); network_setup_read(text, length, &other); CHECK(memcmp(&setup, &other, sizeof(setup)) == 0);
    }
    const char* bad[] = { "ipv6 fe80::5/64", "ipv6 2001:db8::5/129", "ipv6 2001:db8::5/7", "ipv6 ::1/64", "ipv6 ff02::1/64", "ipv6 2001:db8::5/64\nrouter6 2001:db9::1", "ipv6 2001:db8::5/64\nrouter6 2001:db8::5", "ipv6 off\ndns ::1", "ipv6 off\ndns ff02::1" };
    for (int i = 0; i < 9; i++) { network_setup_read(bad[i], strlen(bad[i]), &setup); CHECK(setup.ip6_mode == IP6_AUTOMATIC && net_is_none(setup.ip6_address) && net_is_none(setup.name_servers[0])); }
    const char* strange[] = { "", "1.2.3.4", "2001:db8::5/", "2001:db8::5/64x", "2001:db8::5 /64", "on", "/64", "2001:db8::5/99999999999999999999" };
    for (int i = 0; i < 8; i++) { setup = (struct NetSetup) { .computer_name = "a" }; CHECK(!network_setup_read_ip6(strange[i], &setup) || network_setup_check(&setup) != SETUP_FINE || i == 2); }
    // the longest one fits
    setup = (struct NetSetup) { .is_manual = true, .address = IP(192, 168, 100, 100), .mask = 0xFFFFFF00, .gateway = IP(192, 168, 100, 101), .computer_name = "abcdefghijklmno", .ip6_mode = IP6_MANUAL, .ip6_bits = 128,
        .ip6_address = A("2001:1111:2222:3333:4444:5555:6666:7777"), .ip6_router = A("fe80:1111:2222:3333:4444:5555:6666:7777"), .name_servers = { A("2001:1111:2222:3333:4444:5555:6666:7778"), A("2001:1111:2222:3333:4444:5555:6666:7779") } };
    CHECK(network_setup_check(&setup) == SETUP_FINE); size_t length = network_setup_write(&setup, text); CHECK(length < sizeof(text)); network_setup_read(text, length, &other); CHECK(memcmp(&setup, &other, sizeof(setup)) == 0);
}

static void test_lifetimes() {
    reset(); net_connect(); net_wait_for_ip6(); struct NetAddress first = details().address;
    // a fake packet can't end it at once
    lifetime = best_lifetime = 0; advertise(); wait(10); CHECK(net_is_same(details().address, first));
    now += 1 * HOUR; has_router = false; wait(10); CHECK(net_is_same(details().address, first) && !ip6_has_router());
    now += 1 * HOUR; wait(10); CHECK(!ip6_has_address());
    // after a pause, ask again
    reset(); net_connect(); net_wait_for_ip6(); CHECK(asks == 1); now += 100 * 1000; wait(20); CHECK(asks == 2);
    now += 47 * HOUR; wait(2000); CHECK(ip6_has_address() && ip6_has_router());
    // a new network: the old address is still ours, but the new one is used
    first = details().address; lifetime = best_lifetime = 0; advertise(); network = "2001:db8:7::"; lifetime = 7200; best_lifetime = 3600; advertise(); wait(1500);
    CHECK(net_is_in_network(details().address, A("2001:db8:7::"), 64) && ip6_is_ours(first));
    // private ones are only for private ones
    network = "fd00:5::"; advertise(); wait(1500);
    CHECK(net_is_in_network(ip6_our_address(A("fd00:9::1")), A("fd00:5::"), 64) && net_is_in_network(details().address, A("2001:db8:7::"), 64));
    // many networks: no more than there is room for
    for (int i = 0; i < 30; i++) { static char text[30]; snprintf(text, sizeof(text), "2001:db8:%x::", i + 0x100); network = text; advertise(); wait(10); } wait(1500); CHECK(ip6_has_address());
    // the router leaves
    router_lifetime = 0; advertise(); wait(10); CHECK(!ip6_has_router() && net_prepare(A("2001:4860::1")) == NET_UNREACHABLE);
}

static char got[100]; static uint32_t got_size;
static const char* take(const uint8_t* data, uint32_t length) { CHECK(got_size + length < sizeof(got)); memcpy(got + got_size, data, length); got_size += length; got[got_size] = 0; return NULL; }
static bool never() { return false; }
static const char* get(const char* address) {
    struct HttpUrl url; struct HttpHandlers handlers = { take, never };
    got_size = 0; got[0] = 0;
    const char* problem = http_read_url(address, &url);
    return problem != NULL ? problem : http_get(&url, &handlers);
}

static void test_web() {
    struct HttpUrl url;
    reset(); net_connect(); net_wait_for_ip6();
    CHECK(get("http://a.com/") == NULL && strcmp(got, "hello") == 0 && web6 == 1 && web4 == 0);
    CHECK(strstr((const char*) url.host, "") != NULL && get("http://[2001:db8:9::80]/x") == NULL && web6 == 2 && get("http://[2001:db8:9::80]:80") == NULL && web6 == 3);
    CHECK(http_read_url("https://[2001:db8::1]:8443/a", &url) == NULL && url.port == 8443 && strcmp(url.host, "[2001:db8::1]") == 0 && strcmp(url.path, "/a") == 0);
    const char* bad[] = { "http://[::1", "http://[]/", "http://[1.2.3.4]/", "http://[::1]x/", "http://x[::1]/", "http://::1/", "http://[11111111111111111111111111111111111111111111111111111111111111]/", "http://[" };
    for (int i = 0; i < 8; i++) CHECK(http_read_url(bad[i], &url) != NULL);

    // IPv6 that doesn't work: IPv4 after a moment, and at once the next time
    has_web6 = false; uint64_t start = now;
    CHECK(get("http://a.com/") == NULL && strcmp(got, "hello") == 0 && web4 == 1 && now - start < 3200);
    start = now; CHECK(get("http://a.com/") == NULL && web4 == 2 && now - start < 200);
    now += 11 * 60 * 1000; advertise(); wait(10); has_web6 = true; CHECK(get("http://a.com/") == NULL && web6 == 4);
    // a router that says so is faster
    reset(); net_connect(); net_wait_for_ip6(); is_web6_unreachable = true; start = now; CHECK(get("http://a.com/") == NULL && web4 == 1 && now - start < 200);
    reset(); net_connect(); net_wait_for_ip6(); dns_has_aaaa = false; CHECK(get("http://a.com/") == NULL && web4 == 1);
    reset(); net_connect(); net_wait_for_ip6(); dns_has_a = false; CHECK(get("http://a.com/") == NULL && web6 == 1);
    // only a private address: IPv4 is better for the internet
    reset(); network = "fec0::"; net_connect(); net_wait_for_ip6(); CHECK(get("http://a.com/") == NULL && web4 == 1 && web6 == 0);
    // big parts stay small enough for every network
    reset(); net_connect(); net_wait_for_ip6(); static uint8_t much[5000];
    CHECK(tcp_connect(A("2001:db8:9::80"), 80, 0) == NET_OK); biggest = 0; tcp_send(much, sizeof(much)); tcp_close(); CHECK(biggest == 1280);
}

static void test_answering() {
    uint8_t data[1500] = { 0 };
    reset(); net_connect(); net_wait_for_ip6(); struct NetAddress us = details().address, them = A("2001:db8:1::99");
    for (int i = 0; i < 1000; i++) data[i] = i;
    data[0] = 128; data[1] = 0; hop_limit = 60; arrive6(them, us, 58, data, 1000, 2); last_length = 0; wait(10);
    CHECK(last_length == 1000 && last[0] == 129 && memcmp(last + 4, data + 4, 996) == 0 && net_is_same(last_from, us) && net_is_same(last_to, them));
    last_length = 0; arrive6(them, A("ff02::1"), 58, data, 100, 2); wait(10); CHECK(last_length == 0);
    // who has our address?
    hop_limit = 255; memset(data, 0, 32); data[0] = 135; memcpy(data + 8, us.bytes, 16); data[24] = 1; data[25] = 1; memcpy(data + 26, router_mac, 6);
    struct NetAddress group = A("ff02::1:ff00:0"); memcpy(group.bytes + 13, us.bytes + 13, 3);
    arrive6(them, group, 58, data, 32, 2); wait(10); CHECK(last_length == 32 && last[0] == 136 && last[4] == 0x60 && memcmp(last + 8, us.bytes, 16) == 0 && last[24] == 2 && memcmp(last + 26, our_mac, 6) == 0);
    last_length = 0; arrive6(net_v4(0), group, 58, data, 24, 2); wait(10); CHECK(last[0] == 136 && last[4] == 0x20 && SAME(last_to, "ff02::1"));
    hop_limit = 254; last_length = 0; arrive6(them, group, 58, data, 32, 2); wait(10); CHECK(last_length == 0); // from outside
    // the groups we are in
    memset(data, 0, 28); data[0] = 130; hop_limit = 1; int before = reports; arrive6(A("fe80::1"), A("ff02::1"), 58, data, 28, 2); wait(10); CHECK(reports == before + 1);
    // fake routers
    hop_limit = 254; network = "2001:db8:bad::"; advertise(); wait(1200); hop_limit = 255; uint32_t length = make_advert(data); arrive6(them, A("ff02::1"), 58, data, length, 2); wait(1200);
    CHECK(net_is_same(ip6_our_address(A("2001:db8:bad::1")), us));

    // a visitor, and one for nobody
    uint32_t time; CHECK(net_ping(them, 1, &time) == NET_OK); // or the first answer is lost, while we look for them
    memset(data, 0, 20); set16(data, 5000); set16(data + 2, 81); data[12] = 0x50; data[13] = 2; set32(data + 4, 77); hop_limit = 64;
    arrive6(them, us, 6, data, 20, 16); wait(10); CHECK(last[13] == 20 && get32(last + 8) == 78);
    struct Connection* listener = connection_listen(net_v4(0), NET_BOTH, 81, 2); arrive6(them, us, 6, data, 20, 16); wait(10);
    CHECK(last[13] == 18 && get16(last) == 81); set32(data + 4, 78); set32(data + 8, get32(last + 4) + 1); data[13] = 16; arrive6(them, us, 6, data, 20, 16); wait(10);
    struct Connection* visitor = connection_accept(listener); struct ConnectionInfo info; CHECK(visitor); connection_get_info(visitor, &info); CHECK(net_is_same(info.their_address, them) && info.their_port == 5000);
    connection_cut(visitor); connection_close(listener);

    // nobody can pretend to be this computer, or to come from IPv4
    static struct UdpPort port; memset(&port, 0, sizeof(port)); port.our_port = 99; port.families = NET_BOTH; CHECK(udp_port_open(&port));
    const char* fakes[] = { "::1", "::ffff:10.0.0.1", "ff02::1", "::" };
    for (int i = 0; i < 5; i++) {
        memset(data, 0, 12); set16(data, 7); set16(data + 2, 99); set16(data + 4, 12);
        arrive6(i == 4 ? us : A(fakes[i]), us, 17, data, 12, 6); wait(10); CHECK(udp_port_first(&port) == NULL);
    }
    arrive6(them, us, 17, data, 12, 6); wait(10); CHECK(udp_port_first(&port) && udp_port_first(&port)->length == 4); udp_port_next(&port);
    // parts before it: nothing special, and one piece of a packet
    uint8_t parts[60] = { 60, 0, 1, 4, [8] = 44, 1, 1, 12, [24] = 17 }; memcpy(parts + 32, data, 12);
    for (int i = 0; i < 2; i++) {
        arrive6(them, us, 0, parts, 44, 50); uint8_t* sent = queue[queued - 1].data + 54; memcpy(sent, parts, 44); if (i == 1) set16(sent + 26, 9);
        set16(sent + 38, 0); set16(sent + 38, sum6(them, us, 17, sent + 32, 12)); wait(10); CHECK((udp_port_first(&port) != NULL) == (i == 0)); udp_port_next(&port);
    }
    udp_port_close(&port);
}

static void test_firewall() {
    struct Firewall firewall = { .is_on = true };
    uint8_t data[40] = { 0 };
    firewall_use(&firewall);
    // finding a router, neighbours and names still works
    reset(); CHECK(net_connect() == NET_OK); net_wait_for_ip6(); struct NetAddress us = details().address, them = A("2001:db8:1::99");
    uint32_t time; CHECK(!net_is_none(us) && net_ping(them, 1, &time) == NET_OK);
    data[0] = 135; memcpy(data + 8, us.bytes, 16); data[24] = 1; data[25] = 1; memcpy(data + 26, router_mac, 6);
    last_length = 0; hop_limit = 255; arrive6(them, us, 58, data, 32, 2); wait(10); CHECK(last_length == 32 && last[0] == 136);
    hop_limit = 64; memset(data, 0, 40); data[0] = 128; last_length = 0; arrive6(them, us, 58, data, 20, 2); wait(10); CHECK(last_length == 0);
    struct Connection* listener = connection_listen(net_v4(0), NET_BOTH, 81, 2); CHECK(listener);
    memset(data, 0, 40); set16(data, 5000); set16(data + 2, 81); data[12] = 0x50; data[13] = 2; set32(data + 4, 77);
    last_length = 0; arrive6(them, us, 6, data, 20, 16); wait(10); CHECK(last_length == 0);
    CHECK(firewall_read_rule("allow tcp 81 from 2001:db8:1::/64", &firewall.rules[0])); firewall.num_rules = 1; firewall_use(&firewall);
    arrive6(them, us, 6, data, 20, 16); wait(10); CHECK(last[13] == 18 && get16(last) == 81);
    connection_close(listener); firewall.is_on = false; firewall_use(&firewall);
}

// Packets that are nearly right
static void test_noise() {
    reset(); net_connect(); net_wait_for_ip6(); is_fuzzing = true;
    struct Connection* listener = connection_listen(net_v4(0), NET_BOTH, 81, 5);
    udp_open(50000, net_v4(0), 0);
    for (int i = 0; i < 600000; i++) {
        uint8_t data[400] = { 0 }; uint32_t length = 32; uint8_t kind = 58; int place = 2;
        static const uint8_t kinds[] = { 1, 2, 3, 128, 129, 130, 134, 135, 136 };
        struct NetAddress to = rand() % 3 ? details().address : A("ff02::1"), from = rand() % 2 ? A("fe80::1") : A("2001:db8:1::99");
        switch (rand() % 5) {
            case 0: length = make_advert(data); break;
            case 1: kind = 6; place = 16; length = 20 + rand() % 40; set16(data, rand() % 3); set16(data + 2, 81); data[12] = 0x50; data[13] = rand() % 2 ? 2 : rand(); break;
            case 2: kind = 17; place = 6; length = 8 + rand() % 40; set16(data + 2, 50000); set16(data + 4, length); break;
            case 3: data[0] = kinds[rand() % 9]; memcpy(data + 8, rand() % 2 ? to.bytes : from.bytes, 16); data[24] = 1 + rand() % 2; data[25] = 1; break;
            case 4: data[0] = 1; length = 8 + 40 + 20; data[8] = 0x60; data[14] = rand() % 2 ? 6 : 58; memcpy(data + 16, to.bytes, 16); memcpy(data + 32, from.bytes, 16); data[48] = 128; break;
        }
        for (int j = rand() % 4; j > 0; j--) data[rand() % length] = rand() % 2 ? rand() : 255 * (rand() % 2);
        if (rand() % 8 == 0) length = rand() % length + 1;
        hop_limit = rand() % 10 ? 255 : rand();
        uint32_t checked = length < (uint32_t) place + 2 ? (uint32_t) place + 2 : length;
        arrive6(from, to, kind, data, checked, place);
        uint8_t* packet = queue[queued - 1].data;
        if (rand() % 4 == 0) packet[14 + rand() % 40] = rand();
        if (rand() % 8 == 0) packet[20] = (uint8_t[]) { 0, 43, 44, 60 }[rand() % 4];
        if (rand() % 20 == 0) queue[queued - 1].length = 14 + rand() % queue[queued - 1].length % 60;
        now += 6; net_poll();
        struct Connection* visitor = connection_accept(listener); if (visitor) connection_cut(visitor);
        uint8_t text[UDP_MAX_DATA]; uint32_t size; while (udp_receive(now, text, &size) == NET_OK) CHECK(size <= UDP_MAX_DATA);
        if (i % 1000 == 0) { net_change_setup(&net_setup); connections_init(); listener = connection_listen(net_v4(0), NET_BOTH, 81, 5); now += 600; net_poll(); is_fuzzing = false; advertise(); wait(1200); is_fuzzing = true; }
    }
    udp_close();
}

int main() {
    test_text();
    test_start();
    test_only_ip4();
    test_only_ip6();
    test_taken();
    test_manual();
    test_setup_text();
    test_lifetimes();
    test_web();
    test_answering();
    test_firewall();
    test_noise();
    printf("IPv6: all tests passed\n");
    return 0;
}
