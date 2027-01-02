// Tests for the firewall: reading rules, what gets in and out, and its file.
// Runs on the build machine: make test
#include "firewall.h"
#include "net.h"
#include "udp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

#define NUM_SECTORS 20000
static uint8_t disk[NUM_SECTORS * SECTOR_SIZE];
static int writes_left = -1; // until the power is gone
static uint64_t now = 1000;
static int num_sent = 0;

uint64_t timer_ms() { return now; }
void timer_rest() { now++; }
uint64_t clock_ms() { return 1800000000000; }
void net_poll() {}
bool net_is_stopped() { return false; }
uint32_t net_random() { return rand(); }
void* memory_alloc(size_t size) { return calloc(1, size); }
void memory_free(void* memory) { free(memory); }
bool net_is_here(struct NetAddress address) { return net_is_loop(address) || net_v4_number(address) == 0xC0A80132; }
enum NetResult net_send(struct NetAddress address, uint8_t protocol, const uint8_t* packet, uint32_t length, uint32_t place) {
    (void) address; (void) protocol; (void) packet; (void) length; (void) place; num_sent++; return NET_OK;
}

static bool read_disk(struct BlockDevice* device, uint64_t sector, void* data) { (void) device; memcpy(data, disk + sector * SECTOR_SIZE, SECTOR_SIZE); return true; }
static bool write_disk(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    if (writes_left == 0) return false;
    writes_left -= writes_left > 0;
    memcpy(disk + sector * SECTOR_SIZE, data, SECTOR_SIZE);
    return true;
}
static bool flush_disk(struct BlockDevice* device) { (void) device; return writes_left != 0; }
static struct BlockDevice device = { .num_sectors = NUM_SECTORS, .read = read_disk, .write = write_disk, .flush = flush_disk };
static struct FatVolume volume;

static struct NetAddress at(const char* text) { struct NetAddress address; CHECK(net_read_address(text, &address)); return address; }
static struct FirewallRule rule(const char* text) { struct FirewallRule result; if (!firewall_read_rule(text, &result)) { printf("not read: %s\n", text); exit(1); } return result; }
static void use(bool is_on, int count, const char* const* rules) {
    struct Firewall firewall = { .is_on = is_on, .answers_ping = true, .num_rules = count };
    for (int i = 0; i < count; i++) firewall.rules[i] = rule(rules[i]);
    CHECK(firewall_is_good(&firewall));
    firewall_use(&firewall);
}
#define IN(protocol, from, port) firewall_lets_in(FIREWALL_##protocol, at(from), 40000, port)
#define OUT(protocol, to, port) firewall_lets_out(FIREWALL_##protocol, at(to), port)

static void test_text() {
    static const struct { const char* text; const char* written; } good[] = {
        { "allow tcp 22", NULL }, { "allow 22", NULL }, { "  allow   udp  5000-5010  ", "allow udp 5000-5010" }, { "allow tcp", NULL }, { "block tcp 1-65535", "block tcp" },
        { "allow 1-65535", NULL }, { "allow udp 5000 from 192.168.1.77/24", "allow udp 5000 from 192.168.1.0/24" }, { "allow from 192.168.1.5", NULL },
        { "allow from 192.168.1.5/32", "allow from 192.168.1.5" }, { "block to 203.0.113.0/24", NULL }, { "block tcp 25 to 2001:db8::/32", NULL },
        { "allow tcp 80 from 2001:db8::5", NULL }, { "allow tcp 80-80", "allow tcp 80" }, { "block udp to 10.0.0.0/8", NULL }, { "allow from fe80::1:2/10", "allow from fe80::/10" },
    };
    static const char* const bad[] = {
        "", "allow", "block", "allow 0", "allow 65536", "allow tcp 99999999999999", "allow 20-10", "allow 20-", "allow -20", "allow tcp 22 22", "allow tcp 22 from", "allow tcp 22 to 1.2.3.4",
        "block 25 from 1.2.3.4", "allow from 1.2.3.4/33", "allow from 1.2.3.4/0", "allow from ::/0", "allow from 0.0.0.0", "allow from 0.1.2.3/7", "allow from ::1/129", "allow from 1.2.3", "open tcp 22",
        "allow tcp 22 from 1.2.3.4 x", "allow both 22", "allow tcp 22x", "allow from 1.2.3.4/", "allow from aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "allow tcp 22 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    };
    char text[FIREWALL_TEXT_SIZE];
    struct FirewallRule any;
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        any = rule(good[i].text);
        firewall_write_rule(&any, text);
        if (strcmp(text, good[i].written != NULL ? good[i].written : good[i].text) != 0) { printf("%s became %s\n", good[i].text, text); exit(1); }
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) if (firewall_read_rule(bad[i], &any)) { printf("should be wrong: %s\n", bad[i]); exit(1); }
    // every possible rule can be written and read again
    srand(1);
    for (int i = 0, count = 0; i < 300000; i++) {
        struct FirewallRule made = { .kind = rand() % 4, .protocols = rand() % 5, .first_port = rand() % 3 ? rand() % 65536 : 1, .last_port = rand() % 3 ? rand() % 65536 : 65535 }, again;
        made.bits = rand() % 3 ? rand() % 129 : 0;
        for (int j = 0; j < 16; j++) made.address.bytes[j] = rand() % 4 ? rand() : 0;
        if (made.bits >= 96 && rand() % 2) { memset(made.address.bytes, 0, 10); memset(made.address.bytes + 10, 0xFF, 2); }
        for (int j = made.bits; j < 128; j++) made.address.bytes[j / 8] &= ~(0x80 >> j % 8);
        if (!firewall_is_good_rule(&made)) continue;
        firewall_write_rule(&made, text);
        CHECK(strlen(text) < FIREWALL_TEXT_SIZE && firewall_read_rule(text, &again) && firewall_is_same_rule(&made, &again));
        count++;
        // and anything else doesn't crash it
        for (int j = rand() % 4; j > 0; j--) text[rand() % (strlen(text) + 1)] = " -/.:0159fart"[rand() % 13];
        text[FIREWALL_TEXT_SIZE - 1] = '\0';
        if (firewall_read_rule(text, &again)) CHECK(firewall_is_good_rule(&again));
        CHECK(i < 299999 || count > 50000);
    }
}

static void test_rules() {
    static const char* const rules[] = { "allow tcp 22", "allow udp 5000-5010 from 192.168.1.0/24", "allow from 2001:db8::/32", "block tcp 25", "block to 203.0.113.0/24" };
    use(false, 5, rules);
    CHECK(IN(TCP, "8.8.8.8", 80) && IN(UDP, "8.8.8.8", 80) && OUT(TCP, "1.1.1.1", 25) && firewall_answers_ping());
    use(true, 5, rules);
    CHECK(IN(TCP, "8.8.8.8", 22) && IN(TCP, "2001:abc::1", 22) && !IN(UDP, "8.8.8.8", 22) && !IN(TCP, "8.8.8.8", 21) && !IN(TCP, "8.8.8.8", 23));
    CHECK(IN(UDP, "192.168.1.200", 5000) && IN(UDP, "192.168.1.1", 5010) && !IN(UDP, "192.168.2.1", 5005) && !IN(UDP, "192.168.1.1", 4999) && !IN(UDP, "192.168.1.1", 5011) && !IN(TCP, "192.168.1.1", 5005));
    CHECK(IN(TCP, "2001:db8:1::5", 1234) && IN(UDP, "2001:db8::", 9) && !IN(TCP, "2001:db9::5", 1234));
    CHECK(!OUT(TCP, "1.1.1.1", 25) && OUT(UDP, "1.1.1.1", 25) && OUT(TCP, "1.1.1.1", 26) && !OUT(UDP, "203.0.113.9", 53) && OUT(UDP, "203.0.114.9", 53));
    CHECK(IN(TCP, "127.0.0.1", 80) && IN(UDP, "::1", 80) && IN(TCP, "192.168.1.50", 80) && OUT(TCP, "127.0.0.1", 25)); // this computer
    use(true, 0, NULL);
    CHECK(!IN(TCP, "8.8.8.8", 22) && OUT(TCP, "1.1.1.1", 25));
}

static void arrive(const char* from, uint16_t from_port, uint16_t to_port) {
    uint8_t packet[12] = { from_port >> 8, from_port, to_port >> 8, to_port, 0, 12 };
    udp_packet(at(from), at("192.168.1.50"), packet, sizeof(packet));
}

static void test_packets() {
    static struct UdpPort port = { .families = NET_BOTH };
    struct FirewallBlocked blocked[FIREWALL_MOST_BLOCKED];
    static const char* const rules[] = { "block to 9.9.9.9" };
    int before = firewall_get_blocked(blocked);

    use(true, 1, rules);
    udp_init();
    CHECK(udp_port_open(&port) && before == 0);
#define ARRIVES(from, from_port) (arrive(from, from_port, port.our_port), now++, port.count > 0 ? (udp_port_next(&port), true) : false)
    CHECK(!ARRIVES("8.8.8.8", 53) && firewall_get_blocked(blocked) == 1 && blocked[0].port == port.our_port && blocked[0].count == 1 && !blocked[0].is_outgoing);
    CHECK(udp_port_send(&port, at("8.8.8.8"), 53, (const uint8_t*) "x", 1) == NET_OK && num_sent == 1);
    CHECK(ARRIVES("8.8.8.8", 53) && ARRIVES("8.8.8.8", 53) && !ARRIVES("8.8.8.8", 54) && !ARRIVES("8.8.4.4", 53));
    now += 3 * 60 * 1000;
    CHECK(!ARRIVES("8.8.8.8", 53));
    // a question for everyone can be answered by anyone
    CHECK(udp_port_send(&port, at("255.255.255.255"), 67, (const uint8_t*) "x", 1) == NET_OK && ARRIVES("192.168.1.1", 67) && !ARRIVES("192.168.1.1", 68) && !ARRIVES("fe80::1", 67));
    CHECK(udp_port_send(&port, at("ff02::fb"), 5353, (const uint8_t*) "x", 1) == NET_OK && ARRIVES("fe80::7", 5353) && !ARRIVES("192.168.1.1", 5353));
    CHECK(udp_port_send(&port, at("9.9.9.9"), 53, (const uint8_t*) "x", 1) == NET_BLOCKED && num_sent == 3 && !ARRIVES("9.9.9.9", 53));
    // many others don't push out a new one
    CHECK(udp_port_send(&port, at("8.8.8.8"), 53, (const uint8_t*) "x", 1) == NET_OK);
    for (int i = 0; i < 255; i++) { now++; firewall_expect_answer(net_v4(0x01000000 + i), 1, port.our_port); }
    CHECK(ARRIVES("8.8.8.8", 53));
    now++; firewall_expect_answer(net_v4(0x02000000), 1, port.our_port);
    CHECK(!ARRIVES("8.8.8.8", 53));
    // no program waits there, so nobody needs to know
    int count = firewall_get_blocked(blocked);
    arrive("7.7.7.7", 1, port.our_port - 1);
    CHECK(firewall_get_blocked(blocked) == count);
    // the newest come first, and the oldest get lost
    for (int i = 0; i < 20; i++) { now += 1000; for (int j = 0; j <= i; j++) firewall_was_blocked(i % 2, FIREWALL_TCP, net_v4(0x05000000 + i), 100 + i); }
    CHECK(firewall_get_blocked(blocked) == FIREWALL_MOST_BLOCKED);
    for (int i = 0; i < FIREWALL_MOST_BLOCKED; i++) CHECK(blocked[i].port == 119 - i && blocked[i].count == 20u - i && blocked[i].seconds == (uint32_t) i && blocked[i].is_outgoing == (19 - i) % 2);
    udp_port_close(&port);
}

static bool is_same(const struct Firewall* a, const struct Firewall* b) {
    if (a->is_on != b->is_on || a->answers_ping != b->answers_ping || a->num_rules != b->num_rules) return false;
    for (uint32_t i = 0; i < a->num_rules; i++) if (!firewall_is_same_rule(&a->rules[i], &b->rules[i])) return false;
    return true;
}

static void start() { CHECK(fat_mount(&volume, &device, 0, NUM_SECTORS)); firewall_start(&volume); }

static void write_file(const char* text) {
    struct FatEntry entry;
    if (fat_find(&volume, FIREWALL_PATH, &entry) == FAT_OK) CHECK(fat_remove(&volume, &entry) == FAT_OK);
    CHECK(fat_write_whole(&volume, FIREWALL_PATH, (const uint8_t*) text, strlen(text)) == FAT_OK);
}

static void test_file() {
    struct Firewall old = { .is_on = true, .num_rules = 2, .rules = { rule("allow tcp 22"), rule("block to 2001:db8::/33") } };
    struct Firewall new = { .is_on = true, .answers_ping = true, .num_rules = FIREWALL_MOST_RULES };
    static uint8_t before[sizeof(disk)];

    CHECK(fat_format(&device, 0, NUM_SECTORS) && fat_mount(&volume, &device, 0, NUM_SECTORS) && fat_make_folder(&volume, "/boot") == FAT_OK);
    start();
    CHECK(!firewall_now()->is_on && firewall_now()->answers_ping && firewall_now()->num_rules == 0); // off at first
    for (int i = 0; i < FIREWALL_MOST_RULES; i++) { // as long as they can be
        new.rules[i] = rule("allow udp 10000-20000 from 1111:2222:3333:4444:5555:6666:7777:8888/127");
        new.rules[i].first_port += i;
    }
    CHECK(firewall_change(&new) == FAT_OK);
    start();
    CHECK(is_same(firewall_now(), &new));
    CHECK(firewall_change(&old) == FAT_OK);
    start();
    CHECK(is_same(firewall_now(), &old));

    // the power can go at any time: then it is the old or the new one, but never off
    memcpy(before, disk, sizeof(disk));
    int num_old = 0, num_new = 0;
    for (int writes = 0; num_new < 3; writes++) {
        memcpy(disk, before, sizeof(disk));
        start();
        writes_left = writes;
        firewall_change(&new);
        writes_left = -1;
        start();
        CHECK(is_same(firewall_now(), &old) || is_same(firewall_now(), &new));
        is_same(firewall_now(), &old) ? num_old++ : num_new++;
        CHECK(writes < 500 && firewall_change(&new) == FAT_OK); // and it can be saved later
        start();
        CHECK(is_same(firewall_now(), &new));
    }
    CHECK(num_old > 3);

    write_file("firewall on\r\nsomething else\r\nallow tcp 22\r\nallow tcp nonsense\r\n\r\nblock tcp 25");
    start();
    CHECK(firewall_now()->is_on && firewall_now()->answers_ping && firewall_now()->num_rules == 2);
    static char long_text[9000];
    memset(long_text, 'a', sizeof(long_text) - 1);
    write_file(long_text);
    start();
    CHECK(!firewall_now()->is_on && firewall_now()->num_rules == 0);
    struct Firewall bad = old;
    bad.num_rules = FIREWALL_MOST_RULES + 1;
    CHECK(!firewall_is_good(&bad));
    bad = old; bad.rules[1].first_port = 0;
    CHECK(!firewall_is_good(&bad));
}

int main() {
    test_text();
    test_rules();
    test_packets();
    test_file();
    printf("firewall: all tests passed\n");
    return 0;
}
