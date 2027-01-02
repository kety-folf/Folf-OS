// The pretended USB 2 controller for usb_test.c. It follows the same lists in memory as a real
// one, and is strict about them: see the EHCI specification, chapter 4.
#include "paging.h"
#include "usb_controller_kinds.h"

#include <sys/mman.h>

#define WAS_READ (1u << 31) // not used in any port, so if it is gone, the driver wrote
#define TOLD_AFTER 3

static volatile uint32_t* chip; // its registers
#define CHIP(offset) chip[(0x20 + (offset)) / 4]
static uint32_t ports[5];
static bool is_given_away[5];
static bool is_resetting[5];
static uint32_t owner = 1u << 16 | 1; // the BIOS
static int told_in = 0;
static uint32_t held[200]; // heads that it may still use, until it says otherwise
static int num_held = 0;
static uint32_t held_frames[64];
static int num_held_frames = 0;
static uint64_t pages_used = 0;
static bool is_dead = false;

// ---- Memory: below 4 GB, and bad as soon as it is given back ----

void* pages_alloc_low(uint64_t count) {
    void* page = mmap(NULL, count * PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(page != MAP_FAILED && (uint64_t) page + count * PAGE_SIZE <= 1ull << 32);
    pages_used += count;
    return page;
}
void pages_free(void* start, uint64_t count) {
    pages_used -= count;
    CHECK(munmap(start, count * PAGE_SIZE) == 0); // using it again crashes
}

// ---- Finding devices ----

static struct Fake* find_behind(struct Fake* fake, uint8_t address, struct Fake* hub, int port, struct Fake** found_hub, int* found_port) {
    if (fake == NULL || !fake->is_ready) return NULL;
    if (fake->address == address) { *found_hub = hub; *found_port = port; return fake; }
    for (int i = 0; i < 8 && fake->address != 0; i++) {
        struct Fake* found = find_behind(fake->ports[i], address, fake, i + 1, found_hub, found_port);
        if (found != NULL) return found;
    }
    return NULL;
}
static struct Fake* find_address(uint8_t address, struct Fake** hub, int* port) {
    for (int i = 1; i <= 4; i++) {
        struct Fake* found = is_given_away[i] ? NULL : find_behind(computer.plugged[i], address, NULL, i, hub, port);
        if (found != NULL) return found;
    }
    return NULL;
}

// ---- Heads and lists ----

#define BAD (1u << 6 | 1u << 3)
#define STALLED (1u << 6 | 1u << 10)

static uint8_t* data_at(volatile uint32_t* part, uint32_t done) {
    uint32_t place = (part[3] & 4095) + done;
    CHECK(place / 4096 < 5);
    uint32_t base = part[3 + place / 4096];
    CHECK(place < 4096 || (base & 4095) == 0);
    return (uint8_t*) ((uint64_t) part[8 + place / 4096] << 32 | (base & ~4095u)) + place % 4096;
}
static void copy(volatile uint32_t* part, uint8_t* data, uint32_t length, bool is_in) {
    for (uint32_t i = 0; i < length; i++) { uint8_t* at = data_at(part, i); if (is_in) *at = data[i]; else data[i] = *at; }
}

static void finish(volatile uint32_t* head, volatile uint32_t* part, uint32_t left, uint32_t problem, bool toggle) {
    uint32_t state = (part[2] & 0x8300u) | left << 16 | (problem != 0 ? problem : 3u << 10) | (toggle ? 1u << 31 : 0);
    head[6] = state;
    part[2] = state;
}

// Do everything that is in a list now.
static void work(volatile uint32_t* head, bool is_periodic) {
    static uint8_t data[70000];
    static int result; // of a question
    uint32_t size = head[1] >> 16 & 2047, endpoint = head[1] >> 8 & 15;
    bool sets_toggle = head[1] & 1 << 14;

    for (int count = 0; count < 100; count++) {
        if (head[6] & 1 << 6) return; // stopped
        uint32_t next = (head[6] >> 16 & 0x7FFF) != 0 && !(head[5] & 1) ? head[5] : head[4];
        if (next & 1) return;
        CHECK((next & 31) == 0);
        volatile uint32_t* part = (volatile uint32_t*) (uint64_t) next;
        uint32_t state = part[2];
        if (!(state & 1 << 7)) return;
        CHECK((state & 0x7F) == 0 && (state >> 10 & 3) == 3 && (state >> 12 & 7) == 0);
        uint32_t kind = state >> 8 & 3, length = state >> 16 & 0x7FFF;
        bool toggle = sets_toggle ? state >> 31 : head[6] >> 31;

        struct Fake* hub = NULL;
        int port = 0;
        maybe_pull_out();
        struct Fake* fake = find_address(head[1] & 127, &hub, &port);
        if (fake != NULL) {
            uint32_t speed = head[1] >> 12 & 3;
            CHECK(speed == (fake->speed == USB_HIGH_SPEED ? 2 : fake->speed == USB_LOW_SPEED ? 1 : 0));
            CHECK((head[2] >> 30) == 1);
            if (speed != 2) CHECK(hub->speed < USB_HIGH_SPEED || ((head[2] >> 16 & 127) == hub->address && (int) (head[2] >> 23 & 127) == port));
            CHECK((head[1] >> 27 & 1) == (speed != 2 && sets_toggle));
            CHECK(is_periodic == ((head[2] & 255) != 0) && (head[2] >> 8 & 255) == (is_periodic && speed != 2 ? 0x1C : 0));
        }
        if (is_periodic && fake != NULL && fake->kind != FAKE_RANDOM) { // nothing to say yet?
            if (fake->message_length == 0 || (fake->kind == FAKE_BOTH && endpoint != (fake->message_length == 8 ? 1 : 2))) return;
        }
        if (!sets_toggle && !is_periodic && kind == 1 && fake != NULL && fake->kind == FAKE_NETWORK && fake->block == NULL) return;
        head[3] = next; head[4] = part[0]; head[5] = part[1];
        if (fake == NULL) { finish(head, part, length, BAD, toggle); return; }

        if (sets_toggle) {
            // a question
            CHECK(endpoint == 0);
            if (kind == 2) {
                struct UsbRequest request;
                CHECK(length == 8 && !toggle && (part[1] & 1));
                copy(part, (uint8_t*) &request, 8, false);
                memcpy(fake->old, &request, 8);
                finish(head, part, 0, 0, true);
                result = 0;
                if (request.type == 0 && request.request == 5) {
                    CHECK(fake->address == 0 && request.value > 0 && request.value < 128 && request.length == 0);
                    if (fake->kind == FAKE_RANDOM && rand() % 9 == 0) result = USB_STALLED;
                } else {
                    CHECK(fake->address != 0);
                    if (request.type == 2 && request.request == 1) fake->toggles[(request.index & 15) + (request.index >> 7 & 1) * 16] = false;
                    if (request.type == 0 && request.request == 9) memset(fake->toggles, 0, sizeof(fake->toggles));
                    if ((request.type & USB_IN) || request.length == 0) result = fake_control(fake, request, data);
                    else result = 1;
                }
            } else if (length > 0) {
                struct UsbRequest request;
                memcpy(&request, fake->old, 8);
                CHECK(toggle && request.length == length && kind == (request.type & USB_IN ? 1 : 0) && size == (fake->speed == USB_HIGH_SPEED || fake->address != 0 ? size : 8));
                if (result < 0) { finish(head, part, length, result == USB_STALLED ? STALLED : BAD, toggle); return; }
                if (kind == 0) { copy(part, data, length, false); result = fake_control(fake, request, data); finish(head, part, 0, 0, true); }
                else { copy(part, data, result, true); finish(head, part, length - result, 0, true); }
            } else {
                struct UsbRequest request;
                memcpy(&request, fake->old, 8);
                CHECK(toggle && kind == ((request.type & USB_IN) && request.length > 0 ? 0 : 1));
                if (result < 0) { finish(head, part, 0, result == USB_STALLED ? STALLED : BAD, toggle); return; }
                if (request.type == 0 && request.request == 5) fake->address = request.value;
                finish(head, part, 0, 0, true);
            }
            continue;
        }

        // data. Look at the whole list, because that is what the device gets.
        CHECK(kind < 2);
        uint32_t total = 0;
        for (volatile uint32_t* p = part; p[2] & 1 << 7; p = (volatile uint32_t*) (uint64_t) p[0]) {
            if (kind == 0) for (uint32_t i = 0; i < (p[2] >> 16 & 0x7FFF); i++) data[total + i] = *data_at(p, i);
            uint32_t wanted = p[2] >> 16 & 0x7FFF;
            volatile uint32_t* after = (volatile uint32_t*) (uint64_t) p[0];
            if (after[2] & 1 << 7) CHECK(wanted % size == 0 && !(p[1] & 1));
            total += wanted;
            CHECK(total <= 65536);
        }
        uint32_t number = endpoint + (kind == 1 ? 16 : 0);
        int done;
        if (is_periodic) {
            done = fake->kind == FAKE_RANDOM ? rand() % (int) (total + 1) : fake->message_length < 0 ? USB_STALLED : fake->message_length;
            if (done > 0) memcpy(data, fake->message, done < 8 ? done : 8);
            fake->message_length = 0;
        } else {
            static uint8_t aligned[65536] __attribute__((aligned(65536)));
            if (kind == 0) memcpy(aligned, data, total);
            done = fake_transfer(fake, kind == 1 ? 0x80 : 0, aligned, total);
            if (kind == 1 && done > 0) memcpy(data, aligned, done);
        }
        if (done < 0) { finish(head, part, length, done == USB_STALLED ? STALLED : BAD, toggle); return; }
        if (fake->kind != FAKE_RANDOM) CHECK(toggle == fake->toggles[number]);
        uint32_t moved = 0;
        while (true) {
            uint32_t wanted = part[2] >> 16 & 0x7FFF, now_done = done - moved < wanted ? done - moved : wanted;
            if (kind == 1) for (uint32_t i = 0; i < now_done; i++) *data_at(part, i) = data[moved + i];
            uint32_t packets = now_done == 0 ? 1 : (now_done + size - 1) / size;
            if (now_done < wanted && now_done > 0 && now_done % size == 0) packets++; // an empty one says that this was all
            toggle ^= packets & 1;
            moved += now_done;
            finish(head, part, wanted - now_done, 0, toggle);
            if (now_done < wanted || moved == total) break;
            head[3] = head[4];
            part = (volatile uint32_t*) (uint64_t) head[4];
            head[4] = part[0]; head[5] = part[1];
        }
        fake->toggles[number] = toggle;
    }
}

static volatile uint32_t* head_at(uint32_t link) {
    CHECK((link & 31) == 2);
    return (volatile uint32_t*) (uint64_t) (link & ~31u);
}

static void run_ports() {
    for (int i = 1; i <= 4; i++) {
        uint32_t written = CHIP(0x40 + 4 * i);
        if (!(written & WAS_READ)) { // the driver wrote
            ports[i] &= ~(written & 0x2A);
            if (!(written & 4)) ports[i] &= ~4u;
            if (written & 1 << 13) is_given_away[i] = true;
            if (written & 1 << 8) { CHECK(!(written & 4)); is_resetting[i] = true; }
            else if (is_resetting[i]) {
                is_resetting[i] = false;
                struct Fake* fake = computer.plugged[i];
                if (fake != NULL && fake->speed == USB_HIGH_SPEED) { ports[i] |= 4; fake->is_ready = true; fake->address = 0; }
            }
        }
        if (computer.changes[i]) {
            computer.changes[i] = false;
            ports[i] = (ports[i] | 2) & ~4u;
            if (computer.plugged[i] == NULL) is_given_away[i] = false;
        }
        ports[i] = (ports[i] & 0x2E) | (computer.plugged[i] != NULL && !is_given_away[i]) | (is_resetting[i] ? 1 << 8 : 0) | 1 << 12
            | (is_given_away[i] ? 1 << 13 : 0) | (computer.plugged[i] != NULL && computer.plugged[i]->speed == USB_LOW_SPEED ? 1 << 10 : 2 << 10) | WAS_READ;
        CHIP(0x40 + 4 * i) = ports[i];
    }
}

static void run_chip() {
    uint32_t command = CHIP(0);
    if (is_dead) { for (int i = 0; i < 0x80 / 4; i++) chip[i] = 0xFFFFFFFF; return; }
    if (command & 2) { CHECK(!(command & 1)); CHIP(0) = command = 0; CHIP(0x40) = 0; }
    if (!(CHIP(4) & WAS_READ)) { if (CHIP(4) & 1 << 5) CHIP(4) = 0; }
    uint32_t status = CHIP(4) & 1 << 5;
    CHIP(4) = status | WAS_READ | (command & 1 ? 0 : 1 << 12);
    if (!(CHIP(0x40) & 1)) return;
    run_ports();
    if (!(command & 1)) return;
    CHECK((command & 0x30) == 0x30 && CHIP(0x10) == 0 && CHIP(8) == 0);

    // what it still remembers, and then the circle as it is now
    for (int i = 0; i < num_held; i++) work(head_at(held[i]), false);
    uint32_t link = CHIP(0x18) | 2;
    if (!(command & 1 << 6)) num_held = 0;
    if (!(status & 1 << 5)) do { // some wait until the driver has seen that they told it
        volatile uint32_t* head = head_at(link);
        work(head, false);
        CHECK(num_held < 200);
        held[num_held++] = link;
        link = head[0];
    } while (link != (CHIP(0x18) | 2));
    if (command & 1 << 6 && !(status & 1 << 5)) {
        if (++told_in >= TOLD_AFTER) { told_in = 0; num_held = 0; CHIP(0) = command & ~(1u << 6); CHIP(4) |= 1 << 5; }
    }

    for (int i = 0; i < num_held_frames; i++) work(head_at(held_frames[i]), true);
    num_held_frames = 0;
    volatile uint32_t* frames = (volatile uint32_t*) (uint64_t) CHIP(0x14);
    for (link = frames[CHIP(0xC) >> 3 & 1023]; !(link & 1); link = head_at(link)[0]) {
        work(head_at(link), true);
        CHECK(num_held_frames < 64);
        held_frames[num_held_frames++] = link;
    }
    CHIP(0xC) += 8;
}

uint64_t timer_ms() {
    static bool is_running = false;
    if (chip != NULL && !is_running) { is_running = true; run_chip(); is_running = false; }
    return now++;
}

// ---- The rest of the computer ----

bool pci_next(uint32_t* position, struct PciDevice* device) {
    *device = (struct PciDevice) { .class_code = 0x0C, .subclass = 3, .interface = *position == 0 ? 0x10 : 0x20 };
    return (*position)++ < 2;
}
uint32_t pci_read(const struct PciDevice* device, uint8_t offset) { (void) device; CHECK(offset == 0x68); return owner; }
void pci_write(const struct PciDevice* device, uint8_t offset, uint32_t value) {
    (void) device;
    CHECK(offset == 0x68 || offset == 0x6C);
    if (offset == 0x68) { CHECK(value & 1 << 24); owner = 1u << 24 | 1; } else CHECK((value & 0xFFFF) == 0);
}
uint64_t pci_memory_address(const struct PciDevice* device, int number) {
    (void) device;
    CHECK(number == 0);
    chip = calloc(1, 4096);
    chip[0] = 0x01000020; chip[1] = 1 << 12 | 1 << 4 | 4; chip[2] = 0x6801;
    CHIP(0) = 0x80000; CHIP(4) = 1 << 12;
    return (uint64_t) chip;
}
void pci_enable(const struct PciDevice* device) { CHECK(device->interface == 0x20); }
bool paging_add_device(uint64_t address, uint64_t size) { CHECK(address != 0 && size == 4096); return true; }
const struct UsbControllerKind xhci_kind = { .interface = 0x30 };

static int count_open() {
    int count = 0;
    for (int i = 0; i < MOST_DEVICES; i++) {
        if (devices[i] == NULL) continue;
        struct Fake* fake = find_fake(devices[i]);
        bool is_between = false;
        for (int j = 1; j <= 4; j++) is_between |= fake == &hubs_between[j];
        count += !is_between;
    }
    return count;
}
#define num_open count_open()

static void test_usb_2() {
    uint64_t before = pages_used;

    CHECK(num_controllers == 1 && owner == (1u << 24 | 1) && CHIP(0x40) == 1);

    // slow devices without a hub go to the other controller, and the port comes back later
    for (int i = 0; i < 4; i++) {
        static struct Fake slow = { .kind = FAKE_KEYBOARD };
        slow.speed = i % 2 ? USB_LOW_SPEED : USB_FULL_SPEED;
        computer.plugged[1] = &slow; computer.changes[1] = true;
        look(1); timer_ms(); look(1);
        CHECK(is_given_away[1] && num_open == 0);
        pull_out(&slow);
        look(1);
        static struct Fake hub = { .kind = FAKE_HUB, .speed = USB_HIGH_SPEED };
        plug_in(1, &hub);
        look(1);
        CHECK(!is_given_away[1] && num_open == 1);
        pull_out(&hub);
        look(1);
        CHECK(num_open == 0 && pages_used == before);
    }
}
