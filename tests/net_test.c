// Tests for the network code, using a pretend network. Runs on the build
// machine: make test
#include "bytes.h"
#include "net.h"
#include "string.h"
#include "timer.h"

#include <sanitizer/asan_interface.h>
#include <stdio.h>
#include <stdlib.h>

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

// ---- Pretend time ----

static uint64_t now = 0;
uint64_t timer_ms() { return now; }
void timer_rest() { now++; }

// ---- Pretend network ----

static struct { uint8_t data[2048]; uint32_t length; uint64_t at; } queue[256];
static int queued = 0, taken = 0;
static uint8_t last_sent[2048];
static uint32_t last_length = 0;
static int sent = 0;

// How the network should misbehave
static int lose = 0; // lose this many packets
static int fuzz = 0; // chance out of 100 to damage each answer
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

static void dhcp_server(const uint8_t* message, uint32_t length) {
    uint8_t answer[300] = { 0 };
    CHECK(length >= 300 && message[0] == 1 && get32(message + 236) == 0x63825363);
    CHECK(memcmp(message + 28, our_mac, 6) == 0);
    CHECK(message[240] == 53);
    uint8_t type = message[242];
    CHECK(type == 1 || type == 3);
    if (type == 3) {
        CHECK(message[243] == 50 && get32(message + 245) == OUR_IP);
        CHECK(message[249] == 54 && get32(message + 251) == ROUTER_IP);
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
    *o++ = 6; *o++ = 4; set32(o, ROUTER_IP); o += 4;
    *o++ = 51; *o++ = 4; set32(o, lease); o += 4;
    *o++ = 255;
    arrive_udp(everyone, ROUTER_IP, 67, 0xFFFFFFFF, 68, answer, 300);
}

static void dns_server(uint16_t port, const uint8_t* question, uint32_t length) {
    uint8_t answer[1024];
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
        arrive_udp(our_mac, IP(6, 6, 6, 6), 53, OUR_IP, port, fake, size);
        arrive_udp(our_mac, ROUTER_IP, 54, OUR_IP, port, fake, size);
        fake[0] ^= 1;
        arrive_udp(our_mac, ROUTER_IP, 53, OUR_IP, port, fake, size);
        fake[0] ^= 1; fake[13] ^= 3; // a different name
        arrive_udp(our_mac, ROUTER_IP, 53, OUR_IP, port, fake, size);
    }
    arrive_udp(our_mac, ROUTER_IP, 53, OUR_IP, port, answer, size);
}

static bool send(const uint8_t* data, uint32_t length) {
    CHECK(length >= 60 && length <= 1514);
    CHECK(memcmp(data + 6, our_mac, 6) == 0);
    memcpy(last_sent, data, length);
    last_length = length;
    sent++;
    if (lose > 0) { lose--; return true; }

    if (get16(data + 12) == 0x0806) {
        const uint8_t* arp = data + 14;
        if (get16(arp + 6) != 1 || no_arp) return true;
        CHECK(memcmp(data, everyone, 6) == 0 && get32(arp + 14) == OUR_IP);
        if (get32(arp + 24) != ROUTER_IP && get32(arp + 24) != IP(192, 168, 5, 9)) return true;
        uint8_t reply[60] = { 0 };
        memcpy(reply, our_mac, 6); memcpy(reply + 6, router_mac, 6); memcpy(reply + 12, data + 12, 8);
        set16(reply + 20, 2);
        memcpy(reply + 22, router_mac, 6); set32(reply + 28, get32(arp + 24));
        memcpy(reply + 32, our_mac, 6); set32(reply + 38, OUR_IP);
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
        else if (get16(body + 2) == 53) dns_server(get16(body), body + 8, size - 28);
    } else if (ip[9] == 1 && body[0] == 8) {
        CHECK(sum(body, size - 20, 0) == 0);
        uint8_t reply[1500] = { 0 };
        if (unreachable) {
            reply[0] = 3; reply[1] = 1;
            memcpy(reply + 8, ip, 28);
            set16(reply + 2, sum(reply, 36, 0));
            arrive_ip(our_mac, ROUTER_IP, OUR_IP, 1, reply, 36);
        } else {
            memcpy(reply, body, size - 20);
            reply[0] = 0; set16(reply + 2, 0); set16(reply + 2, sum(reply, size - 20, 0));
            arrive_ip(our_mac, to, OUR_IP, 1, reply, size - 20);
        }
    }
    return true;
}

static uint32_t receive(uint8_t data[RECEIVE_SIZE]) {
    // reading past the end of a packet stops the test
    ASAN_UNPOISON_MEMORY_REGION(data, RECEIVE_SIZE);
    if (taken == queued) { queued = taken = 0; return 0; }
    if (queue[taken].at > now) return 0;
    uint32_t length = queue[taken].length;
    memcpy(data, queue[taken++].data, length);
    ASAN_POISON_MEMORY_REGION(data + length, RECEIVE_SIZE - length);
    return length;
}

static bool has_link() { return !link_down; }

static struct NetworkCard card = { .name = "Test", .has_link = has_link, .send = send, .receive = receive };

static void reset() {
    memcpy(card.mac, our_mac, 6);
    lose = fuzz = dns_error = queued = taken = sent = 0;
    no_dhcp = no_arp = nak_once = fake_dns = bad_checksum = unreachable = link_down = false;
    lease = 3600;
    now += 1000000;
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

static void test_ping() {
    uint32_t time;
    reset();
    CHECK(net_ping(SERVER_IP, 1, &time) == NET_NO_ADDRESS);
    CHECK(net_connect() == NET_OK);
    CHECK(net_ping(SERVER_IP, 1, &time) == NET_OK && time >= 5 && time < 10);
    CHECK(net_ping(IP(192, 168, 5, 9), 2, &time) == NET_OK);
    CHECK(net_ping(OUR_IP, 2, &time) == NET_OK);
    lose = 1;
    CHECK(net_ping(SERVER_IP, 3, &time) == NET_TIMEOUT);
    CHECK(net_ping(SERVER_IP, 4, &time) == NET_OK);
    unreachable = true;
    CHECK(net_ping(SERVER_IP, 5, &time) == NET_UNREACHABLE);
    CHECK(net_ping(IP(192, 168, 5, 200), 6, &time) == NET_UNREACHABLE); // nobody there
    unreachable = false;
    now += 100000; // the router's card address is forgotten
    lose = 2;
    CHECK(net_ping(SERVER_IP, 7, &time) == NET_OK);
    now += 100000;
    no_arp = true;
    CHECK(net_ping(SERVER_IP, 8, &time) == NET_UNREACHABLE);
}

static void test_names() {
    uint32_t address = 0;
    char name[400];
    reset();
    CHECK(net_connect() == NET_OK);
    CHECK(net_find_address("8.8.4.4", &address) == NET_OK && address == IP(8, 8, 4, 4));
    CHECK(net_find_address("255.0.10.1", &address) == NET_OK && address == IP(255, 0, 10, 1));
    CHECK(net_find_address("example.com", &address) == NET_OK && address == SERVER_IP);
    fake_dns = true;
    address = 0;
    CHECK(net_find_address("Example.com.", &address) == NET_OK && address == SERVER_IP);
    fake_dns = false;
    lose = 2;
    CHECK(net_find_address("a-b.c1.org", &address) == NET_OK);
    dns_error = 3;
    CHECK(net_find_address("none.example", &address) == NET_NAME_NOT_FOUND);
    dns_error = 2;
    CHECK(net_find_address("broken.example", &address) == NET_TIMEOUT);
    dns_error = 0;

    const char* bad[] = { "", ".", "a..b", ".com", "a b", "http://a.com", "a/b" };
    for (int i = 0; i < 7; i++) CHECK(net_find_address(bad[i], &address) == NET_BAD_NAME);
    memset(name, 'a', sizeof(name));
    name[64] = '\0'; CHECK(net_find_address(name, &address) == NET_BAD_NAME);
    name[63] = '\0'; CHECK(net_find_address(name, &address) == NET_OK);
    for (int i = 0; i < 399; i++) name[i] = i % 50 == 49 ? '.' : 'a';
    name[398] = 'a'; name[399] = '\0'; CHECK(net_find_address(name, &address) == NET_BAD_NAME);
    name[253] = '\0'; CHECK(net_find_address(name, &address) == NET_OK); // the longest allowed
    name[253] = 'a'; name[254] = '\0'; CHECK(net_find_address(name, &address) == NET_BAD_NAME);

    net_settings.name_server = 0;
    CHECK(net_find_address("example.com", &address) == NET_NO_NAME_SERVER);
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
    CHECK(net_ping(SERVER_IP, 1, &time) == NET_OK);
    set16(arp + 20, 2); set32(arp + 38, OUR_IP); arp[22 + 5] = 66;
    memcpy(arp, our_mac, 6);
    arrive(arp, 60);
    now += 10; net_poll();
    CHECK(net_ping(SERVER_IP, 2, &time) == NET_OK); // send() checks the card address
}

// Damaged packets may cause errors, but must never crash or hang.
static void test_damage() {
    int worked = 0;
    uint32_t value;
    for (int round = 0; round < 20000; round++) {
        srand(round);
        reset();
        // no answers from others, whose forged addresses would trip send()
        fuzz = 0;
        if (round % 2) fuzz = 60;
        bool connected = net_connect() == NET_OK;
        fuzz = 0;
        if (!connected || net_settings.address != OUR_IP || net_settings.gateway != ROUTER_IP
            || net_settings.name_server != ROUTER_IP || net_settings.mask != 0xFFFFFF00) continue;
        if (net_ping(SERVER_IP, 0, &value) != NET_OK) continue; // learn the router's card address
        fuzz = 70;
        worked += net_find_address("example.com", &value) == NET_OK;
        worked += net_ping(SERVER_IP, 1, &value) == NET_OK;
    }
    CHECK(worked > 1000);
}

// Pure noise, with just enough right to get deep into the code.
static void test_noise() {
    int received_count = 0;
    reset();
    CHECK(net_connect() == NET_OK);
    udp_open(5000, 0, 6000);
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

int main() {
    test_connect();
    test_ping();
    test_names();
    test_answering();
    test_damage();
    test_noise();
    printf("network: all tests passed\n");
    return 0;
}
