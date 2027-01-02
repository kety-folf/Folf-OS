// Tests for the drivers of network cards, with pretended cards: what they do when the driver
// writes to their registers. Runs on the build machine: make test. It follows the
// documentation of Intel, and the drivers of Linux for Realtek.
#include "network_drivers.h"
#include "pages.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s (card %04X)\n", __FILE__, __LINE__, #condition, now_card); \
        exit(1); \
    } \
} while (0)

static int now_card = 0;
static uint64_t now = 0;
static uint8_t chip[0x20000] __attribute__((aligned(4096)));
#define R8(place) (*(volatile uint8_t*) (chip + (place)))
#define R16(place) (*(volatile uint16_t*) (chip + (place)))
#define R32(place) (*(volatile uint32_t*) (chip + (place)))
#define R64(place) (*(volatile uint64_t*) (chip + (place)))

static const uint8_t mac[6] = { 0x00, 0xE0, 0x4C, 1, 2, 3 };
static uint8_t wire[2048]; // the last packet that was sent
static uint32_t wire_length;
static int num_sent;
static uint32_t place_in, place_out; // in the lists
static bool is_realtek, is_new_list, cable_wakes, is_broken;
static uint32_t version, num_resets, num_phy_resets;
static uint16_t inside[65536]; // registers behind a register
static void (*run_chip)();

uint64_t timer_ms() { if (run_chip != NULL) run_chip(); return now++ / 4; }
void timer_rest() { now += 4; if (run_chip != NULL) run_chip(); }
static int pieces = 0;
void* memory_alloc(size_t size) { pieces++; return calloc(1, size); }
void memory_free(void* memory) { pieces -= memory != NULL; free(memory); }
void* pages_alloc_low(uint64_t count) {
    void* memory = mmap(NULL, count * PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(memory != MAP_FAILED);
    memset(memory, 0xA5, count * PAGE_SIZE);
    return memory;
}
bool paging_add_device(uint64_t address, uint64_t size) { CHECK(address == (uint64_t) chip && size <= sizeof(chip)); return true; }
static uint32_t revision;
static int memory_number; // realtek cards have them in different places
uint32_t pci_read(const struct PciDevice* device, uint8_t offset) { (void) device; CHECK(offset == 8); return revision; }
uint64_t pci_memory_address(const struct PciDevice* device, int number) { (void) device; return number == memory_number ? (uint64_t) chip : 0; }
static bool is_enabled;
void pci_enable(const struct PciDevice* device) { (void) device; is_enabled = true; }

// ---- Realtek ----

struct Entry { uint16_t length, flags; uint32_t vlan; uint64_t address; } __attribute__((packed));
#define ENTRY(place) ((volatile struct Entry*) (uint64_t) R32(place))

static bool is_old, is_100, is_8125, has_inside;

static void realtek_send() {
    volatile struct Entry* ring = ENTRY(0x20);
    CHECK(((uint64_t) ring & 255) == 0 && R32(0x24) == 0 && (R8(0x37) & 4));
    while (ring[place_out].flags & 0x8000) {
        uint16_t flags = ring[place_out].flags;
        CHECK((flags & 0x3FFF) == 0x3000 && ring[place_out].length >= 60 && ring[place_out].length <= 1514);
        wire_length = ring[place_out].length;
        memcpy(wire, (void*) ring[place_out].address, wire_length);
        num_sent++;
        ring[place_out].flags &= ~0x8000;
        place_out = flags & 0x4000 ? 0 : place_out + 1;
        CHECK(place_out < 8);
    }
}

static void run_realtek() {
    if (is_broken) return; // it never answers
    if (R8(0x37) & 0x10) {
        CHECK(!is_8125 || R32(0x38) == 0);
        uint8_t link = R8(0x6C), media = R8(0x58);
        memset(chip, 0, 0x5000);
        memcpy(chip, mac, 6);
        R8(0x6C) = link; R8(0x58) = media;
        R32(0x40) = version << 20;
        R32(0xF0) = 1 << 19; R8(0xD3) = 0x80 | 2; // closed
        place_in = place_out = 0;
        num_resets++;
    }
    if (is_old) {
        for (int i = 0; i < 4; i++) {
            uint32_t state = R32(0x10 + i * 4);
            if (!(state & 1 << 13)) {
                wire_length = state & 0x1FFF;
                if (wire_length > 0) { memcpy(wire, (void*) (uint64_t) R32(0x20 + i * 4), wire_length); num_sent++; }
                R32(0x10 + i * 4) = state | 1 << 13;
            }
        }
        return;
    }
    static uint32_t answers[2]; // what the driver finds there, until it writes something else
    uint32_t question = R32(0x60);
    if (question == answers[0]) { }
    else if (question >> 31) { CHECK(!has_inside); if ((question >> 16 & 31) == 0 && (question & 0x1200) == 0x1200 && cable_wakes) R8(0x6C) |= 2; R32(0x60) = question & 0x7FFFFFFF; }
    else if (question != 0) R32(0x60) = 1u << 31;
    answers[0] = R32(0x60);
    question = R32(0xB8);
    if (question == answers[1]) { }
    else if (question >> 31) {
        uint32_t place = question >> 15 & 0xFFFF;
        CHECK(has_inside && place >= 0xA400 && place < 0xA440);
        if (place == 0xA400 && (question & 0x1200) == 0x1200 && cable_wakes) R8(0x6C) |= 2;
        R32(0xB8) = question & 0x7FFFFFFF;
    } else if (question != 0) R32(0xB8) = 1u << 31;
    answers[1] = R32(0xB8);
    if (R8(0x37) & 4) {
        int poll = is_8125 ? 0x90 : is_100 ? 0xD9 : 0x38;
        if (R8(poll) != 0) { CHECK(R8(poll) == (is_8125 ? 1 : 0x40)); R8(poll) = 0; realtek_send(); }
    }
}

static bool realtek_arrive(const uint8_t* data, uint32_t length, uint16_t error) {
    volatile struct Entry* ring = ENTRY(0xE4);
    CHECK(((uint64_t) ring & 255) == 0 && R32(0xE8) == 0 && (R8(0x37) & 8) && (R32(0x44) & 0x3F) == 0x0E && R32(0x08) == 0xFFFFFFFF && R32(0x0C) == 0xFFFFFFFF);
    if (!(ring[place_in].flags & 0x8000)) return false;
    CHECK((ring[place_in].length & 0x3FFF) == 2048);
    uint16_t last = ring[place_in].flags & 0x4000;
    CHECK((last != 0) == (place_in == 63));
    memcpy((void*) ring[place_in].address, data, length);
    memset((uint8_t*) ring[place_in].address + length, 0xCC, 4); // the checksum
    ring[place_in].length = length + 4;
    ring[place_in].flags = last | 0x3000 | error;
    place_in = last ? 0 : place_in + 1;
    return true;
}

static uint32_t old_place;
static void old_arrive(const uint8_t* data, uint32_t length, bool is_good) {
    uint8_t* buffer = (uint8_t*) (uint64_t) R32(0x30);
    uint8_t header[4] = { is_good, 0, (length + 4) & 255, (length + 4) >> 8 };
    memcpy(buffer + old_place, header, 4);
    memcpy(buffer + old_place + 4, data, length); // a packet goes on after the end
    old_place = (old_place + 4 + length + 4 + 3) / 4 * 4 % 32768;
    R8(0x37) &= ~1;
}

static void fill(uint8_t* data, uint32_t length) { for (uint32_t i = 0; i < length; i++) data[i] = rand(); }

static void check_sending(struct NetworkCard* card) {
    uint8_t data[1514];
    for (int i = 0; i < 40; i++) {
        uint32_t length = i == 0 ? 1514 : i == 1 ? 42 : 1 + rand() % 1514;
        fill(data, length);
        int before = num_sent;
        CHECK(card->send(card, data, length));
        run_chip();
        CHECK(num_sent == before + 1 && memcmp(wire, data, length) == 0);
        if (is_realtek) { CHECK(wire_length == (length < 60 ? 60 : length)); for (uint32_t j = length; j < wire_length; j++) CHECK(wire[j] == 0); } else CHECK(wire_length == length);
    }
    CHECK(!card->send(card, data, 0) && !card->send(card, data, 1515));
}

static void check_receiving(struct NetworkCard* card, bool (*arrive)(const uint8_t* data, uint32_t length, uint16_t error), uint16_t error) {
    static uint8_t packets[200][1514];
    static uint32_t lengths[200];
    uint8_t data[RECEIVE_SIZE];

    CHECK(card->receive(card, data) == 0);
    for (int round = 0; round < 50; round++) {
        int count = 0, most = round % 7 == 0 ? 200 : 1 + rand() % 50;
        while (count < most) {
            lengths[count] = 60 + rand() % 1455; fill(packets[count], lengths[count]);
            bool is_bad = rand() % 10 == 0;
            if (!arrive(packets[count], lengths[count], is_bad ? error : 0)) break;
            count += !is_bad;
        }
        if (most == 200) CHECK(count > 40 && count < 65); // the list was full
        for (int i = 0; i < count; i++) CHECK(card->receive(card, data) == lengths[i] && memcmp(data, packets[i], lengths[i]) == 0);
        CHECK(card->receive(card, data) == 0);
    }
}

static void test_realtek(uint16_t device, uint32_t chip_version, uint8_t pci_revision, int number) {
    struct PciDevice pci = { .vendor = 0x10EC, .device = device };
    uint8_t data[RECEIVE_SIZE];
    now_card = device;
    is_realtek = true; run_chip = run_realtek; revision = pci_revision; memory_number = number; version = chip_version;
    bool is_slow = device == 0x8139, is_pci = device == 0x8169;
    is_old = is_slow && pci_revision < 0x20; is_100 = is_slow && !is_old;
    is_8125 = device == 0x8125 || device == 0x8126 || device == 0x8127; has_inside = !is_slow && !is_pci && version >= 0x4C0;

    for (int i = 0; i < 2; i++) {
        bool has_cable = i == 0;
        memset(chip, 0xFF, 0x5000); memset(inside, 0, sizeof(inside));
        R8(0x37) = 0x0C; R32(0x60) = R32(0xB8) = R32(0xB0) = 0; R8(0x6C) = has_cable ? 2 : 0; R8(0x58) = has_cable ? 0 : 4; R32(0x38) = 0;
        cable_wakes = true; is_enabled = false; num_resets = 0;
        struct NetworkCard* card = realtek_start(&pci);
        CHECK(card != NULL && is_enabled && num_resets == 1 && memcmp(card->mac, mac, 6) == 0 && memcmp(card->name, "Realtek RTL", 11) == 0);
        CHECK(is_slow ? card->has_link(card) == has_cable : card->has_link(card));
        CHECK((R8(0x37) & 0x0C) == 0x0C && R8(0x50) == 0 && (R32(0x40) >> 24 & 3) == 3 && memcmp(chip, mac, 6) == 0);
        if (has_inside) CHECK(!(R32(0xF0) & 1 << 19) && !(R8(0xD3) & 0x80));
        if (!is_slow) CHECK(R16(0xDA) == 2048 && !(R16(0xE0) & 0x60));
        if (is_100) CHECK((R16(0xE0) & 3) == 3);
        check_sending(card);
        if (!is_old) {
            check_receiving(card, realtek_arrive, 0x0020);
            R8(is_slow ? 0x58 : 0x6C) = is_slow ? 4 : 0; CHECK(!card->has_link(card));
            memory_free(card);
            continue;
        }
        R8(0x37) |= 1; old_place = 0;
        CHECK(card->receive(card, data) == 0);
        for (int j = 0; j < 2000; j++) {
            uint8_t packet[1514];
            uint32_t length = 60 + rand() % 1455;
            fill(packet, length);
            old_arrive(packet, length, true);
            CHECK(card->receive(card, data) == length && memcmp(data, packet, length) == 0);
            CHECK(R16(0x38) == (uint16_t) (old_place - 16));
            R8(0x37) |= 1;
            if (j % 100 == 0) { // after a damaged one, it starts again
                old_arrive(packet, length, false);
                CHECK(card->receive(card, data) == 0 && (R8(0x37) & 0x0C) == 0x0C && R16(0x38) == (uint16_t) -16);
                old_place = 0; R8(0x37) |= 1;
            }
        }
        memory_free(card);
    }

    // it is broken, or doesn't know its address
    int before = pieces;
    is_broken = true; CHECK(realtek_start(&pci) == NULL); is_broken = false;
    CHECK(pieces == before);
}

// ---- Intel ----

static uint32_t flags_seen;
static bool has_old_phy; // the part for the cable, asleep

static void run_intel() {
    if (is_broken) return;
    uint32_t control = R32(0);
    if (control & 1u << 31) num_phy_resets++;
    if (control & 1 << 26) {
        if (num_resets == 0) flags_seen = (R32(0x5BBC) >> 13 & 1) | (R32(0x2404) == 0xA2) << 1 | (R32(0x1000) == 8) << 2;
        uint32_t link = R32(8);
        memset(chip, 0, 0x6000);
        R32(8) = link;
        R32(0) = 1 << 3 | 1 << 11;
        memcpy(chip + 0x5400, mac, 4); R16(0x5404) = mac[4] | mac[5] << 8;
        place_in = place_out = 0;
        num_resets++;
    }
    uint32_t question = R32(0x20);
    if (question != 0 && !(question & 1 << 28)) {
        bool is_there = (question >> 21 & 31) == 2;
        if (is_there && (question & 0xFFFF) == 0x1200) { R32(8) |= 2; has_old_phy = false; }
        R32(0x20) = question | 1 << 28 | (is_there ? 0 : 1 << 30);
    }
    if (!(R32(0x400) & 2)) return;
    uint64_t ring = R64(0x3800);
    CHECK((ring & 127) == 0 && R32(0x3808) == 8 * 16 && (R32(0x3828) & 1 << 25));
    while (place_out != R32(0x3818)) {
        uint8_t* entry = (uint8_t*) ring + place_out * 16;
        uint64_t address = *(uint64_t*) entry;
        uint32_t command = *(uint32_t*) (entry + 8), more = *(uint32_t*) (entry + 12);
        CHECK(!(more & 1));
        if (is_new_list) CHECK((command & 0xFFFF0000) == 0x2B300000 && more >> 14 == (command & 0xFFFF)); else CHECK(command >> 16 == 0x0B00 && more == 0);
        wire_length = command & 0xFFFF;
        memcpy(wire, (void*) address, wire_length);
        num_sent++;
        *(uint32_t*) (entry + 12) = 1;
        place_out = (place_out + 1) % 8;
    }
}

static bool intel_arrive(const uint8_t* data, uint32_t length, uint16_t error) {
    uint64_t ring = R64(0x2800);
    CHECK((ring & 127) == 0 && R32(0x2808) == 64 * 16 && (R32(0x2828) & 1 << 25) && (R32(0x100) & 0x04008012) == 0x04008012);
    CHECK(R32(0x280C) == (is_new_list ? 0x02000002u : 0));
    if (place_in == R32(0x2818)) return false; // full
    uint8_t* entry = (uint8_t*) ring + place_in * 16;
    CHECK(*(uint64_t*) (entry + 8) == 0);
    memcpy((void*) *(uint64_t*) entry, data, length);
    if (is_new_list) {
        *(uint64_t*) entry = 0x1234567812345678; // written over
        *(uint32_t*) (entry + 8) = 3 | (uint32_t) error << 31;
        *(uint16_t*) (entry + 12) = length;
    } else {
        *(uint16_t*) (entry + 8) = length;
        entry[12] = 3; entry[13] = error;
    }
    place_in = (place_in + 1) % 64;
    return true;
}

static void test_intel(uint16_t device, bool has_new_list, uint32_t wanted_flags, bool keeps_phy) {
    struct PciDevice pci = { .vendor = 0x8086, .device = device };
    now_card = device;
    is_realtek = false; run_chip = run_intel; is_new_list = has_new_list; memory_number = 0;
    for (int i = 0; i < 2; i++) {
        bool has_cable = i == 0;
        memset(chip, 0, sizeof(chip)); R32(8) = has_cable ? 2 : 0;
        num_resets = num_phy_resets = 0; is_enabled = false; has_old_phy = true;
        struct NetworkCard* card = intel_start(&pci);
        CHECK(card != NULL && is_enabled && memcmp(card->mac, mac, 6) == 0 && memcmp(card->name, "Intel ", 6) == 0);
        CHECK(flags_seen == wanted_flags && num_resets == (has_cable || keeps_phy ? 1 : 2) && num_phy_resets == (has_cable || keeps_phy ? 0 : 1));
        CHECK(has_old_phy == (has_cable || keeps_phy) && card->has_link(card) == !(!has_cable && keeps_phy));
        CHECK((R32(0) & (1u << 3 | 1 << 11 | 1 << 12 | 1 << 26 | 1u << 31)) == 0 && (R32(0) & 1 << 6) && (R32(0x5404) >> 31));
        check_sending(card);
        check_receiving(card, intel_arrive, 1);
        memory_free(card);
    }
    int before = pieces;
    is_broken = true; CHECK(intel_start(&pci) == NULL); is_broken = false;
    CHECK(pieces == before);
}

int main() {
    srand(1);
    test_realtek(0x8139, 0, 0x10, 1);
    test_realtek(0x8139, 0, 0x20, 1);
    test_realtek(0x8169, 0x980, 0x10, 1); // would look like a newer one
    static const uint16_t versions[] = { 0x380, 0x340, 0x3C0, 0x280, 0x2C1, 0x2C8, 0x480, 0x448, 0x4C0, 0x509, 0x541, 0x502 };
    for (size_t i = 0; i < sizeof(versions) / sizeof(*versions); i++) test_realtek(i % 2 ? 0x8168 : 0x8136, versions[i], 0x15, 2);
    test_realtek(0x8125, 0x609, 5, 2);
    test_realtek(0x8125, 0x641, 5, 2);
    test_realtek(0x8125, 0x688, 5, 2);
    test_realtek(0x8126, 0x649, 1, 2);
    test_realtek(0x8127, 0x6C9, 1, 2);

    test_intel(0x100E, false, 0, false);
    test_intel(0x10D3, false, 0, false);
    test_intel(0x104D, false, 4, false); // 82566
    test_intel(0x153B, false, 0, true); // I217
    test_intel(0x15B8, false, 1, true); // I219
    test_intel(0x10C9, true, 0, false); // 82576
    test_intel(0x1533, true, 2, false); // I210
    test_intel(0x15F3, true, 2, false); // I225

    struct PciDevice other = { .vendor = 0x8086, .device = 0x1234 };
    CHECK(intel_start(&other) == NULL && realtek_start(&other) == NULL);
    printf("All network card tests passed\n");
    return 0;
}
