// Tests for USB devices: hubs, keyboards, mice and flash drives, also when they are pulled
// out at the worst moment. The controller and the devices are only pretended. Runs on the
// build machine: make test
// With -DUSB_2, the driver for USB 2 (ehci.c) is real, and only its controller is pretended.
#include "../src/impl/kernel/usb.c"
#include "ahci.h"
#include "ata.h"
#include "drives.h"
#include "fat.h"
#include "interrupts.h"
#include "keyboard.h"
#include "mouse.h"
#include "network_card.h"
#include "nvme.h"
#include "pages.h"
#include "usb_keys.h"
#include "usb_mouse.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// what was plugged in stays in memory (see drives.h), so count the pieces instead
const char* __asan_default_options() { return "detect_leaks=0"; }

// ---- Pretended devices ----

enum FakeKind { FAKE_KEYBOARD, FAKE_MOUSE, FAKE_DRIVE, FAKE_HUB, FAKE_BOTH, FAKE_RANDOM, FAKE_NETWORK };

#define DISK_SECTORS 20000
typedef uint32_t __attribute__((aligned(1))) Loose32;

struct Fake {
    enum FakeKind kind;
    enum UsbSpeed speed;
    struct Fake* ports[8]; // of a hub
    bool changes[8];
    bool is_ready;

    // what it sends next
    uint8_t message[8];
    int message_length; // 0 for none, -1 for a problem

    // a flash drive
    uint8_t* sectors;
    uint8_t envelope[31];
    bool has_envelope;
    bool is_refused;
    int sense;
    uint8_t lights;
    uint8_t protocol;
    const uint8_t* messages; // what a mouse says about them, or NULL
    uint8_t messages_size;

    // a network card
    bool has_blocks; // NCM
    bool is_strange; // says things that are wrong
    bool is_on;
    uint8_t* block; // what comes next, or NULL
    uint32_t block_length;
    uint8_t sent[2048]; // the last packet
    uint32_t sent_length;
    int num_sent;

    // only with USB_2
    uint8_t address;
    bool toggles[32];
    uint8_t old[USB_CONTROL_SIZE];
};

#ifdef USB_2
static struct {
#else
struct UsbController {
    struct UsbPort ports[5];
#endif
    struct Fake* plugged[5];
    bool changes[5];
} computer;
static struct Fake hubs_between[5]; // slow devices need one with USB 2
static uint64_t now = 0;
#ifndef USB_2
static int num_open = 0; // devices that the controller knows
#endif
static int problems = 0; // one in so many transfers of a drive goes wrong
static struct Fake* pulled_later = NULL;
static int pull_after = 0;

static struct Fake* find_fake(const struct UsbDevice* device) {
    if (device->hub == NULL) {
        return computer.plugged[device->port];
    }
    struct Fake* hub = find_fake(device->hub);
    return hub != NULL ? hub->ports[device->port - 1] : NULL;
}

static void pull_out(struct Fake* fake) {
    for (int i = 1; i <= 4; i++) {
        if (hubs_between[i].ports[0] == fake) { hubs_between[i].ports[0] = NULL; pull_out(&hubs_between[i]); return; }
    }
    for (int i = 1; i <= 4; i++) {
        if (computer.plugged[i] == fake) { computer.plugged[i] = NULL; computer.changes[i] = true; }
        for (int j = 0; j < 8 && computer.plugged[i] != NULL; j++) {
            if (computer.plugged[i]->ports[j] == fake) { computer.plugged[i]->ports[j] = NULL; computer.plugged[i]->changes[j] = true; }
        }
    }
    timer_ms(); // the controller notices
}

static void plug_in(int port, struct Fake* fake) {
#ifdef USB_2
    if (fake->speed > USB_HIGH_SPEED) fake->speed = USB_HIGH_SPEED;
    if (fake->speed < USB_HIGH_SPEED) {
        hubs_between[port] = (struct Fake) { .kind = FAKE_HUB, .speed = USB_HIGH_SPEED, .ports = { fake } };
        fake->is_ready = false; fake->has_envelope = false;
        fake = &hubs_between[port];
    }
#endif
    computer.plugged[port] = fake; computer.changes[port] = true; fake->is_ready = false; fake->has_envelope = false;
    timer_ms();
}

// every use of a device can be the one where it disappears
static void maybe_pull_out() {
    if (pulled_later != NULL && pull_after-- == 0) { pull_out(pulled_later); pulled_later = NULL; }
}

#ifndef USB_2
static struct Fake* use(const struct UsbDevice* device) { maybe_pull_out(); return find_fake(device); }

int controller_start() { return 1; }
struct UsbController* controller_get(int number) { CHECK(number == 0); return &computer; }
int controller_num_ports(const struct UsbController* controller) { (void) controller; return 4; }
struct UsbPort* controller_port(struct UsbController* controller, int port) { return &controller->ports[port]; }
bool controller_is_connected(struct UsbController* controller, int port) { return controller->plugged[port] != NULL; }
bool controller_take_change(struct UsbController* controller, int port) { bool is = controller->changes[port]; controller->changes[port] = false; return is; }
bool controller_reset_port(struct UsbController* controller, int port, bool is_retry, enum UsbSpeed* speed) {
    struct Fake* fake = controller->plugged[port];
    (void) is_retry;
    if (fake == NULL) return false;
    fake->is_ready = true;
    *speed = fake->speed;
    return true;
}

bool controller_add(struct UsbDevice* device) {
    struct Fake* fake = use(device);
    if (fake == NULL || !fake->is_ready) return false;
    CHECK(device->speed == fake->speed);
    if (device->hub != NULL && device->hub->speed == USB_HIGH_SPEED && fake->speed < USB_HIGH_SPEED) CHECK(device->translator == device->hub->slot && device->translator_port == device->port);
    device->buffer = calloc(1, 4096);
    device->slot = ++num_open;
    device->pipes[0].number = 1;
    return true;
}
void controller_remove(struct UsbDevice* device) { free(device->buffer); num_open--; }
bool controller_set_control_size(struct UsbDevice* device, uint16_t size) { CHECK(size == (device->speed >= USB_SUPER_SPEED ? 512 : 64)); return true; }
bool controller_set_hub(struct UsbDevice* device, uint8_t num_ports, uint8_t think_time) { (void) think_time; CHECK(num_ports == 4 || find_fake(device) == NULL || find_fake(device)->kind == FAKE_RANDOM); return true; }
struct UsbPipe* controller_open(struct UsbDevice* device, const struct UsbEndpoint* endpoint) {
    for (int i = 1; i < USB_PIPES; i++) {
        if (device->pipes[i].number == 0) {
            device->pipes[i] = (struct UsbPipe) { .device = device, .number = (endpoint->address & 15) * 2 + (endpoint->address >> 7), .address = endpoint->address, .packet_size = endpoint->packet_size };
            return &device->pipes[i];
        }
    }
    return NULL;
}

#endif

static int give(uint8_t* buffer, const void* data, int length, int wanted) {
    length = length < wanted ? length : wanted;
    memcpy(buffer, data, length);
    return length;
}

// First a way that only its own driver knows, then the one for all
static int describe_network(const struct Fake* fake, uint8_t number, uint8_t* to) {
    static const uint8_t own[] = { 9, 2, 25, 0, 1, 1, 0, 0x80, 50,  9, 4, 0, 0, 1, 255, 255, 0, 0,  7, 5, 0x81, 2, 0, 2, 0 };
    static const uint8_t common[] = { 9, 2, 0, 0, 2, 2, 0, 0x80, 50,  9, 4, 0, 0, 1, 2, 6, 0, 0,  5, 0x24, 0, 0x10, 1,  5, 0x24, 6, 0, 1,
        13, 0x24, 0x0F, 4, 0, 0, 0, 0, 0xEA, 5, 0, 0, 0,  7, 5, 0x83, 3, 16, 0, 9,
        9, 4, 1, 0, 0, 10, 0, 0, 0,  9, 4, 1, 1, 2, 10, 0, 0, 0,  7, 5, 0x81, 2, 0, 2, 0,  7, 5, 2, 2, 0, 2, 0 };
    int length = number == 0 ? sizeof(own) : sizeof(common);
    memcpy(to, number == 0 ? own : common, length);
    if (number != 0) { to[2] = length; to[15] = fake->has_blocks ? 0x0D : 6; }
    if (fake->speed >= USB_SUPER_SPEED) for (int i = 0; i < length; i += to[i]) if (to[i + 1] == 5 && to[i + 3] == 2) to[i + 5] = 4;
    for (int i = rand() % 4; fake->is_strange && i > 0; i--) to[9 + rand() % (length - 9)] = rand() % 2 ? rand() % 16 : rand();
    return length;
}

static int describe(const struct Fake* fake, uint8_t* to) {
    static const uint8_t input[] = { 9, 4, 0, 0, 1, 3, 1, 1, 0,  9, 0x21, 0x11, 1, 0, 1, 0x22, 63, 0,  7, 5, 0x81, 3, 8, 0, 10 };
    static const uint8_t drive[] = { 9, 4, 0, 0, 2, 8, 6, 0x50, 0,  7, 5, 0x81, 2, 0, 4, 0,  6, 0x30, 15, 0, 0, 0,  7, 5, 2, 2, 0, 4, 0,  6, 0x30, 15, 0, 0, 0 };
    static const uint8_t hub[] = { 9, 4, 0, 0, 1, 9, 0, 0, 0,  7, 5, 0x81, 3, 1, 0, 12 };
    uint8_t* at = to + 9;

    memcpy(to, (uint8_t[]) { 9, 2, 0, 0, 1, 1, 0, 0x80, 50 }, 9);
    if (fake->kind == FAKE_DRIVE) {
        memcpy(at, drive, sizeof(drive)); at += sizeof(drive);
    } else if (fake->kind == FAKE_HUB) {
        memcpy(at, hub, sizeof(hub)); at += sizeof(hub);
    } else {
        memcpy(at, input, sizeof(input)); at[7] = fake->kind == FAKE_MOUSE ? 2 : 1; if (fake->messages != NULL) at[16] = fake->messages_size; at += sizeof(input);
        if (fake->kind == FAKE_BOTH) { memcpy(at, input, sizeof(input)); at[2] = 1; at[7] = 2; at[20] = 0x82; at += sizeof(input); }
    }
    for (uint8_t* part = to; part < at; part += part[0]) {
        if (part[1] == 5 && (part[3] & 3) == 2 && fake->speed < USB_SUPER_SPEED) part[5] = 2; // 512 bytes
    }
    to[2] = at - to;
    return at - to;
}

static int fake_control(struct Fake* fake, struct UsbRequest request, uint8_t* buffer) {
    uint8_t text[2048] = { 0 };

    CHECK(request.length <= USB_CONTROL_SIZE);
    if (fake == NULL) return USB_FAILED;
    if (fake->kind == FAKE_RANDOM) {
        for (size_t i = 0; i < sizeof(text); i++) text[i] = rand() % 3 ? rand() % 12 : rand();
        if (request.value == 0x0100) text[7] = 64;
        if (request.type == 0xA3 && request.length == 4) text[0] = text[2] = 0; // nothing behind it
        return rand() % 9 == 0 ? USB_STALLED : give(buffer, text, rand() % 3 ? request.length : rand() % 64, request.length);
    }
    if (fake->kind == FAKE_NETWORK) {
        if (fake->is_strange && rand() % 20 == 0) return USB_STALLED;
        switch (request.type << 8 | request.request) {
            case 0x8006:
                if (request.value >> 8 == 1) return give(buffer, (uint8_t[]) { 18, 1, 0, 2, 0, 0, 0, fake->speed >= 4 ? 9 : 64, 1, 2, 3, 4, 0, 1, 1, 2, 3, 2 }, 18, request.length);
                if (request.value == 0x0304) { uint8_t digits[] = { 26, 3, '0', 0, '2', 0, '0', 0, '0', 0, 'C', 0, '0', 0, 'f', 0, 'F', 0, 'e', 0, 'E', 0, '0', 0, '1', 0 }; if (fake->is_strange) digits[2 + rand() % 24] = rand(); return give(buffer, digits, 26, request.length); }
                if (request.value >> 8 == 2) return give(buffer, text, describe_network(fake, request.value & 255, text), request.length);
                break;
            case 0x0009: CHECK(request.value == 2 || fake->is_strange); return 0;
            case 0x010B: CHECK(fake->is_strange || (request.value == 1 && request.index == 1)); return 0;
            case 0x2143: CHECK(request.value == 0x0E && (request.index == 0 || fake->is_strange)); fake->is_on = true; return 0;
            case 0xA180: {
                uint8_t rules[28] = { 28, 0, 1, 0, 0, 0, 1, 0,  4, 0, 0, 0, 4, 0, 0, 0,  0, 0x20, 0, 0, 32, 0, 14, 0, 16, 0, 1, 0 }; // at most 64 KB
                if (fake->is_strange) for (int i = rand() % 4; i > 0; i--) rules[rand() % 28] = rand() % 2 ? 0 : rand();
                CHECK(fake->has_blocks || fake->is_strange);
                return give(buffer, rules, 28, request.length);
            }
            case 0x2186: CHECK(request.length == 4 && *(Loose32*) buffer == 16384); return 4;
        }
    }
    switch (request.type << 8 | request.request) {
        case 0x8006:
            if (request.value >> 8 == 1) return give(buffer, (uint8_t[]) { 18, 1, 0, 2, 0, 0, 0, fake->speed >= 4 ? 9 : 64, 1, 2, 3, 4, 0, 1, 1, 2, 3, 1 }, 18, request.length);
            if (request.value >> 8 == 3) return give(buffer, (uint8_t[]) { 10, 3, 'F', 0, 'o', 0, 'x', 0, 0xE9, 2 }, 10, request.length);
            return give(buffer, text, describe(fake, text), request.length);
        case 0x0009: CHECK(request.value == 1); return 0;
        case 0x8106: return fake->messages == NULL ? USB_STALLED : give(buffer, fake->messages, fake->messages_size, request.length);
        case 0x210B: fake->protocol = request.value; return 0;
        case 0x210A: return fake->kind == FAKE_MOUSE && request.request == 10 ? USB_STALLED : 0; // not every device knows this
        case 0x2109: fake->lights = buffer[0]; return 1;
        case 0x0201: return 0;
        case 0xA1FE: return rand() % 2 ? USB_STALLED : give(buffer, "", 1, 1);
        case 0x21FF: fake->has_envelope = false; return 0;
        case 0xA006: return give(buffer, (uint8_t[]) { 9, 0x29, 4, 0x20, 0, 10, 0, 0, 0 }, 9, request.length);
        case 0x200C: return 0;
        case 0xA300: {
            int port = request.index - 1;
            CHECK(port >= 0 && port < 4);
            struct Fake* other = fake->ports[port];
            uint16_t state[2] = { other == NULL ? 0 : 1 | (other->is_ready ? 2 : 0) | (other->speed == USB_LOW_SPEED ? 1 << 9 : other->speed == USB_HIGH_SPEED ? 1 << 10 : 0), fake->changes[port] };
            return give(buffer, state, 4, request.length);
        }
        case 0x2303: if (request.value == 4 && fake->ports[request.index - 1] != NULL) { fake->ports[request.index - 1]->is_ready = true; fake->ports[request.index - 1]->address = 0; } return 0;
        case 0x2301: if (request.value == 16) fake->changes[request.index - 1] = false; return 0;
    }
    printf("request %02x %02x\n", request.type, request.request);
    CHECK(!"a known request");
    return 0;
}

// Strict about what comes, as a real card can be
static int network_transfer(struct Fake* fake, uint8_t address, uint8_t* data, uint32_t length) {
    uint32_t size = fake->speed >= USB_SUPER_SPEED ? 1024 : 512;
    if (address & 0x80) {
        CHECK(length == 16384 && fake->block != NULL);
        int given = fake->block_length;
        memcpy(data, fake->block, given);
        fake->block = NULL;
        return given;
    }
    CHECK(length % size != 0 || fake->is_strange); // or it doesn't know that this was all
    fake->num_sent++;
    if (fake->has_blocks && !fake->is_strange) {
        uint32_t list = data[10] | data[11] << 8;
        CHECK(memcmp(data, "NCMH", 4) == 0 && data[4] == 12 && (data[8] | data[9] << 8) == (int) length && list % 16 == 0 && list >= 12);
        uint32_t place = data[list + 8] | data[list + 9] << 8;
        CHECK(memcmp(data + list, "NCM0", 4) == 0 && data[list + 4] == 16 && data[list + 6] == 0 && *(Loose32*) (data + list + 12) == 0 && place >= list + 16);
        CHECK(place % 32 == 14);
        fake->sent_length = data[list + 10] | data[list + 11] << 8;
        CHECK(place + fake->sent_length <= length);
        data += place;
    } else fake->sent_length = length;
    if (fake->is_strange) return length;
    CHECK(fake->sent_length <= sizeof(fake->sent));
    memcpy(fake->sent, data, fake->sent_length);
    return length;
}

// A flash drive
static int fake_transfer(struct Fake* fake, uint8_t address, void* data, uint32_t length) {
    uint8_t* command;

    CHECK((uint64_t) data / 65536 == ((uint64_t) data + length - 1) / 65536);
    if (fake == NULL) return USB_FAILED;
    if (fake->kind == FAKE_RANDOM) { for (uint32_t i = 0; i < length; i++) ((uint8_t*) data)[i] = rand(); return rand() % 4 ? (int) length : USB_FAILED; }
    if (fake->kind == FAKE_NETWORK) return problems > 0 && rand() % problems == 0 ? USB_STALLED : network_transfer(fake, address, data, length);
    if (problems > 0 && rand() % problems == 0) { fake->has_envelope = false; return rand() % 2 ? USB_FAILED : USB_STALLED; }
    if (!fake->has_envelope) {
        if (length != 31 || (address & 0x80)) return USB_STALLED;
        memcpy(fake->envelope, data, 31);
        CHECK(memcmp(data, "USBC", 4) == 0 && fake->envelope[13] == 0 && fake->envelope[14] <= 16);
        fake->has_envelope = true;
        fake->is_refused = false;
        uint32_t sector = fake->envelope[17] << 24 | fake->envelope[18] << 16 | fake->envelope[19] << 8 | fake->envelope[20];
        uint32_t count = fake->envelope[22] << 8 | fake->envelope[23];
        if (fake->envelope[15] != 3 && fake->sense != 0) fake->is_refused = true;
        else if (fake->envelope[15] == 0x35) { fake->sense = 5; fake->is_refused = true; }
        else if (fake->envelope[15] == 0x28 || fake->envelope[15] == 0x2A) CHECK(sector + count <= DISK_SECTORS);
        return 31;
    }
    command = fake->envelope + 15;
    uint32_t wanted = *(Loose32*) (fake->envelope + 8);
    if (wanted > 0 && fake->envelope[12] != 0xFF) {
        uint8_t is_in = fake->envelope[12];
        CHECK(length == wanted && (address & 0x80) == is_in);
        fake->envelope[12] = 0xFF; // only the receipt is left
        if (fake->is_refused) return USB_STALLED;
        uint32_t sector = command[2] << 24 | command[3] << 16 | command[4] << 8 | command[5];
        switch (command[0]) {
            case 0x03: memset(data, 0, length); ((uint8_t*) data)[2] = fake->sense; if (fake->sense != 2 || rand() % 3 == 0) fake->sense = 0; return 18;
            case 0x12: memset(data, 0, length); memcpy((uint8_t*) data + 8, "Folf    Stick  3        1.0", 27); return 36;
            case 0x25: memcpy(data, (uint8_t[]) { 0, 0, (DISK_SECTORS - 1) >> 8, (DISK_SECTORS - 1) & 255, 0, 0, 2, 0 }, 8); return 8;
            case 0x28: memcpy(data, fake->sectors + sector * 512, length); return length;
            case 0x2A: memcpy(fake->sectors + sector * 512, data, length); return length;
        }
        CHECK(!"a known command");
    }
    CHECK(length == 13 && (address & 0x80));
    memcpy(data, "USBS", 4);
    memcpy((uint8_t*) data + 4, fake->envelope + 4, 4);
    *(Loose32*) ((uint8_t*) data + 8) = fake->is_refused ? wanted : 0;
    ((uint8_t*) data)[12] = fake->is_refused;
    fake->has_envelope = false;
    return 13;
}

#ifdef USB_2
#include "usb_2_test.h"
#else
int controller_control(struct UsbDevice* device, struct UsbRequest request) { return fake_control(use(device), request, device->buffer); }
int controller_transfer(struct UsbPipe* pipe, void* data, uint32_t length, uint32_t most_ms) { CHECK(most_ms > 0); return fake_transfer(use(pipe->device), pipe->address, data, length); }
bool controller_clean(struct UsbPipe* pipe) { return find_fake(pipe->device) != NULL; }
static struct { const struct UsbPipe* pipe; void* data; uint32_t length; } wanted[2]; // from the network
static int num_done = 0;
static void finish_network(struct Fake* fake, struct UsbPipe* pipe, void* data, uint32_t length) {
    int result = fake == NULL ? USB_FAILED : fake_transfer(fake, pipe->address, data, length);
    pipe->problem = result < 0 ? result : 0; pipe->left = result < 0 ? 0 : length - result; pipe->is_waiting = false;
    num_done++;
}
void controller_listen(struct UsbPipe* pipe, void* data, uint32_t length) {
    struct Fake* fake = find_fake(pipe->device);
    CHECK(length >= 1 && !pipe->is_waiting);
    pipe->is_waiting = true;
    if (fake == NULL || (fake->kind != FAKE_NETWORK && fake->kind != FAKE_RANDOM)) return;
    if (!(pipe->address & 0x80)) { finish_network(fake, pipe, data, length); return; }
    if (length <= 64) return; // a message
    int i = wanted[0].pipe == NULL || wanted[0].pipe == pipe ? 0 : 1;
    wanted[i].pipe = pipe; wanted[i].data = data; wanted[i].length = length;
}
bool controller_is_heard(const struct UsbPipe* pipe) {
    struct Fake* fake = find_fake(pipe->device);
    for (int i = 0; i < 2; i++) {
        if (wanted[i].pipe != pipe || !pipe->is_waiting) continue;
        if (fake != NULL && fake->kind == FAKE_NETWORK && fake->block == NULL) return false;
        wanted[i].pipe = NULL;
        finish_network(fake, (struct UsbPipe*) pipe, wanted[i].data, wanted[i].length);
    }
    if (!pipe->is_waiting) return true;
    return fake != NULL && fake->message_length != 0 && (fake->kind != FAKE_BOTH || pipe->address == (fake->message_length == 8 ? 0x81 : 0x82));
}
int controller_heard(const struct UsbPipe* pipe, uint32_t length) {
    struct Fake* fake = find_fake(pipe->device);
    if (fake == NULL || !pipe->is_waiting) return pipe->problem != 0 ? pipe->problem : pipe->left <= length ? (int) (length - pipe->left) : 0;
    int result = fake->message_length;
    ((struct UsbPipe*) pipe)->is_waiting = false;
    fake->message_length = 0;
    if (result < 0) return USB_STALLED;
    memcpy(pipe->device->buffer + USB_DRIVER_BUFFER + (pipe - pipe->device->pipes) * USB_PIPE_BUFFER, fake->message, result);
    return result;
}
static bool is_locked = false;
void controller_poll() {}
bool controller_try_lock() { CHECK(!is_locked); is_locked = true; return true; }
void controller_lock() { CHECK(!is_locked); is_locked = true; }
void controller_unlock() { CHECK(is_locked); is_locked = false; }
uint64_t timer_ms() { return now++; }
#endif

// ---- The rest of the kernel ----

static struct NetworkCard* network_cards[2];
static int num_cards = 0;
bool net_add_card(struct NetworkCard* card) { CHECK(num_cards < 2); network_cards[num_cards++] = card; return true; }
void net_forget_card(struct NetworkCard* card) { CHECK(num_cards > 0); if (network_cards[0] == card) network_cards[0] = network_cards[1]; else CHECK(network_cards[1] == card); num_cards--; }
void timer_rest() { timer_ms(); }

bool interrupts_disable() { return false; }
void interrupts_enable() {}
struct Task* tasks_current() { return NULL; }
struct Task* tasks_new() { return NULL; }
void tasks_start(struct Task* task, void (*run)()) { (void) task; (void) run; }
void tasks_rest_for(uint32_t ms) { (void) ms; }
void crash(const char* reason) { printf("crash: %s\n", reason); exit(1); }
static int pieces = 0;
uint64_t clock_ms() { return 0; }
bool user_memory_hold(uint64_t address, uint64_t size, bool can_write) { (void) address; (void) size; (void) can_write; return true; }
void user_memory_let_go() { }
void* memory_alloc(size_t size) { pieces++; return calloc(1, size); }
void memory_free(void* memory) { pieces -= memory != NULL; free(memory); }
void* pages_alloc(uint64_t count) { return calloc(count, PAGE_SIZE); }
uint64_t pages_available_for_kernel() { return 1000; }
uint64_t pages_total() { return 1000; }
static uint8_t own_disk[DISK_SECTORS * 512];
static bool own_read(struct BlockDevice* device, uint64_t sector, void* data) { (void) device; memcpy(data, own_disk + sector * 512, 512); return true; }
static bool own_write(struct BlockDevice* device, uint64_t sector, const void* data) { (void) device; memcpy(own_disk + sector * 512, data, 512); return true; }
static bool own_flush(struct BlockDevice* device) { (void) device; return true; }
int ata_find_disks(struct BlockDevice disks[ATA_MAX_DISKS]) {
    disks[0] = (struct BlockDevice) { .name = "own", .num_sectors = DISK_SECTORS, .read = own_read, .write = own_write, .flush = own_flush };
    fat_format(&disks[0], 0, DISK_SECTORS);
    return 1;
}
int ahci_find_disks(struct BlockDevice* disks, int most) { (void) disks; CHECK(most == 7); return 0; }
int nvme_find_disks(struct BlockDevice* disks, int most) { (void) disks; CHECK(most == 7); return 0; }

static char typed[1000];
static int mouse_wheel = 0, keyboards = 0, mice = 0, mouse_x = 0, mouse_y = 0, mouse_buttons = 0;
static bool caps_lock = false;
static bool down[512];
void keyboard_handle_key(uint8_t key, bool is_extended, bool is_pressed) {
    down[key | is_extended << 8] = is_pressed;
    sprintf(typed + strlen(typed), "%s%s%02X ", is_pressed ? "" : "-", is_extended ? "E" : "", key);
}
void keyboard_count_others(int change) { keyboards += change; }
bool keyboard_is_caps_lock_on() { return caps_lock; }
void mouse_count_others(int change) { mice += change; }
void mouse_move(int kind, int x, int y, uint8_t buttons) { CHECK(kind == MOUSE_USB); mouse_x += x; mouse_y += y; mouse_buttons = buttons; }

void mouse_turn(int steps) { mouse_wheel += steps; }

// ---- Tests ----

// How real mice describe what they send
static const uint8_t normal_mouse[] = { 5, 1, 9, 2, 0xA1, 1, 9, 1, 0xA1, 0, 5, 9, 0x19, 1, 0x29, 3, 0x15, 0, 0x25, 1, 0x95, 3, 0x75, 1, 0x81, 2, 0x95, 1, 0x75, 5, 0x81, 1,
    5, 1, 9, 0x30, 9, 0x31, 9, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 8, 0x95, 3, 0x81, 6, 0xC0, 0xC0 };
static const uint8_t big_mouse[] = { 5, 1, 9, 6, 0xA1, 1, 0x85, 1, 5, 7, 0x19, 0xE0, 0x29, 0xE7, 0x75, 1, 0x95, 8, 0x81, 2, 0xC0, // also some keys
    5, 1, 9, 2, 0xA1, 1, 0x85, 2, 9, 1, 0xA1, 0, 5, 9, 0x19, 1, 0x29, 0x10, 0x75, 1, 0x95, 0x10, 0x81, 2,
    5, 1, 0xA4, 0x16, 1, 0xF8, 0x26, 0xFF, 7, 0x75, 12, 0x95, 2, 9, 0x30, 9, 0x31, 0x81, 6, 0xB4, 0x15, 0x81, 0x25, 0x7F, 0x75, 8, 0x95, 1, 9, 0x38, 0x81, 6,
    5, 12, 0x0A, 0x38, 2, 0x95, 1, 0x81, 6, 0xC0, 0xC0 };
static const uint8_t tablet[] = { 5, 1, 9, 2, 0xA1, 1, 5, 9, 0x19, 1, 0x29, 8, 0x75, 1, 0x95, 8, 0x81, 2, 5, 1, 9, 0x30, 9, 0x31, 0x75, 16, 0x95, 2, 0x81, 2, 0xC0 };

static void test_messages() {
    struct MouseReport report;
    struct MouseMessage message;

    CHECK(usb_mouse_understand(normal_mouse, sizeof(normal_mouse), &report) && report.number == 0 && report.size == 4);
    CHECK(usb_mouse_read(&report, (uint8_t[]) { 5, 0xFF, 0x80, 1 }, 4, &message) && message.x == -1 && message.y == -128 && message.wheel == -1 && message.buttons == 1);
    CHECK(!usb_mouse_read(&report, (uint8_t[]) { 5, 0xFF, 0x80 }, 3, &message));
    CHECK(usb_mouse_understand(big_mouse, sizeof(big_mouse), &report) && report.number == 2 && report.size == 8);
    CHECK(usb_mouse_read(&report, (uint8_t[]) { 2, 2, 0, 0xFE, 0x5F, 0x12, 0xFE, 0 }, 8, &message) && message.x == -2 && message.y == 0x125 && message.wheel == 2 && message.buttons == 2);
    CHECK(!usb_mouse_read(&report, (uint8_t[]) { 1, 2, 0, 0, 0, 0, 0, 0 }, 8, &message));
    CHECK(!usb_mouse_understand(tablet, sizeof(tablet), &report) && !usb_mouse_understand(tablet, 0, &report));

    for (int i = 0; i < 200000; i++) { // damaged ones
        uint8_t data[120], text[64];
        const uint8_t* from = i % 2 ? normal_mouse : big_mouse;
        size_t size = i % 2 ? sizeof(normal_mouse) : sizeof(big_mouse);
        memcpy(data, from, size);
        for (int j = rand() % 5; j >= 0; j--) data[rand() % size] = rand();
        uint8_t* exact = malloc(size);
        memcpy(exact, data, size);
        if (usb_mouse_understand(exact, rand() % 4 ? size : rand() % size, &report) && report.size <= sizeof(text)) {
            uint8_t* input = malloc(report.size);
            for (uint32_t j = 0; j < report.size; j++) input[j] = rand();
            usb_mouse_read(&report, input, report.size, &message);
            free(input);
        }
        free(exact);
    }
}

static void look_around() { while (look(1)) {} usb_input_update(); }

static bool was_typed(const char* text) {
    bool is = strcmp(typed, text) == 0;
    if (!is) printf("typed: %s\n", typed);
    typed[0] = '\0';
    return is;
}

static void send(struct Fake* fake, const uint8_t* data, int length) {
    if (data != NULL) memcpy(fake->message, data, length);
    fake->message_length = length;
#ifdef USB_2
    for (int i = 0; i < 20; i++) timer_ms();
#endif
    usb_tick();
}
#define KEYS(...) (uint8_t[8]) { __VA_ARGS__ }

static struct Fake* make_drive(bool has_partitions) {
    struct Fake* fake = calloc(1, sizeof(*fake));
    struct BlockDevice disk[ATA_MAX_DISKS];
    *fake = (struct Fake) { .kind = FAKE_DRIVE, .speed = USB_SUPER_SPEED, .sectors = calloc(DISK_SECTORS, 512), .sense = 6 };
    ata_find_disks(disk); // only to format it
    if (!has_partitions) {
        memcpy(fake->sectors, own_disk, DISK_SECTORS * 512);
    } else {
        uint8_t* entry = fake->sectors + 446;
        entry[4] = 6; entry[8] = 64; *(Loose32*) (entry + 12) = 9000;
        entry[16 + 4] = 6; *(Loose32*) (entry + 16 + 8) = 10000; *(Loose32*) (entry + 16 + 12) = 9000;
        fake->sectors[510] = 0x55; fake->sectors[511] = 0xAA;
        fat_format(disk, 0, 9000);
        memcpy(fake->sectors + 64 * 512, own_disk, 9000 * 512);
        memcpy(fake->sectors + 10000 * 512, own_disk, 9000 * 512);
    }
    return fake;
}

static void test_input() {
    static struct Fake keyboard = { .kind = FAKE_KEYBOARD, .speed = USB_FULL_SPEED }, mouse = { .kind = FAKE_MOUSE, .speed = USB_LOW_SPEED };
    static struct Fake both = { .kind = FAKE_BOTH, .speed = USB_FULL_SPEED }, hub = { .kind = FAKE_HUB, .speed = USB_HIGH_SPEED };

    int before = pieces;
    plug_in(1, &keyboard);
    look_around();
    CHECK(keyboards == 1 && mice == 0 && num_open == 1 && keyboard.lights == 1);
    int position = 0;
    const struct UsbDevice* device = usb_next(&position);
    if (device->kinds == USB_HUB) device = usb_next(&position); // the one between
    CHECK(strcmp(device->name, "Fox?") == 0 && device->kinds == USB_KEYBOARD && usb_next(&position) == NULL);

    send(&keyboard, KEYS(0, 0, 4), 8);
    CHECK(was_typed("1E "));
    send(&keyboard, KEYS(2, 0, 4, 5), 8);
    CHECK(was_typed("2A 30 "));
    send(&keyboard, KEYS(1, 1, 1, 1, 1, 1, 1, 1), 8); // too many at once: nothing changes
    CHECK(was_typed(""));
    send(&keyboard, KEYS(0, 0, 5), 8);
    CHECK(was_typed("-1E -2A "));
    send(&keyboard, KEYS(0x10, 0, 5, 0x52, 0x58, 0x59), 8);
    CHECK(was_typed("E1D E48 E1C 4F "));
    send(&keyboard, KEYS(0, 0, 0xFF, 0xE8), 8); // unknown ones
    CHECK(was_typed("-30 -E48 -E1C -4F -E1D "));
    send(&keyboard, KEYS(0), 8);
    typed[0] = '\0';

    // holding a key repeats it, until it is let go
    send(&keyboard, KEYS(0, 0, 0x2C), 8);
    now += 300; usb_tick(); CHECK(was_typed("39 "));
    now += 110; usb_tick(); CHECK(was_typed("39 "));
    usb_tick(); CHECK(was_typed(""));
    now += 40; usb_tick(); CHECK(was_typed("39 "));
    send(&keyboard, KEYS(0), 8);
    now += 1000; usb_tick(); CHECK(was_typed("-39 "));

    caps_lock = true; usb_input_update(); CHECK(keyboard.lights == 3);

    // a problem is repaired in the background
    send(&keyboard, NULL, -1);
    usb_tick();
    usb_input_update();
    send(&keyboard, KEYS(0, 0, 6), 8);
    CHECK(was_typed("2E "));

    // pulled out while a key is down
    pull_out(&keyboard);
    look_around();
    CHECK(was_typed("-2E ") && keyboards == 0 && num_open == 0);

    // behind a hub, and plugged in again in another order
    hub.ports[1] = &keyboard; hub.ports[3] = &mouse;
    keyboard.is_ready = false;
    plug_in(2, &hub);
    plug_in(3, &both);
    look_around();
    CHECK(keyboards == 2 && mice == 2 && num_open == 4);
    send(&mouse, (uint8_t[]) { 1, 5, 0xFD }, 3);
    CHECK(mouse_x == 5 && mouse_y == -3 && mouse_buttons == 1);
    CHECK(mouse.protocol == 0);
    send(&mouse, (uint8_t[]) { 1, 1, 1, 9 }, 4); // what comes after that can be anything
    CHECK(mouse_x == 6 && mouse_y == -2);
    send(&both, KEYS(0, 0, 0x28), 8);
    CHECK(was_typed("1C "));
    send(&both, (uint8_t[]) { 2, 0, 0 }, 3);
    CHECK(mouse_buttons == 2);
    pull_out(&mouse);
    look_around();
    CHECK(mice == 1 && mouse_buttons == 0 && num_open == 3);
    mouse.messages = big_mouse; mouse.messages_size = sizeof(big_mouse);
    hub.ports[3] = &mouse; hub.changes[3] = true; mouse.is_ready = false;
    look_around();
    CHECK(mice == 2);
    CHECK(mouse.protocol == 1);
    mouse_x = 0; mouse_wheel = 0;
    send(&mouse, (uint8_t[]) { 2, 1, 0, 9, 0, 0, 0xFF, 0 }, 8);
    CHECK(mouse_x == 9 && mouse_wheel == 1 && mouse_buttons == 1);
    send(&mouse, (uint8_t[]) { 1, 1, 0, 9, 0, 0, 0xFF, 0 }, 8);
    CHECK(mouse_x == 9 && mouse_wheel == 1);
    pull_out(&hub);
    pull_out(&both);
    look_around();
    CHECK(mice == 0 && keyboards == 0 && num_open == 0);
    typed[0] = '\0';

    // hubs in hubs, and more than are allowed
    static struct Fake hubs[8];
    for (int i = 0; i < 8; i++) {
        hubs[i] = (struct Fake) { .kind = FAKE_HUB, .speed = USB_HIGH_SPEED, .ports = { i < 7 ? &hubs[i + 1] : NULL } };
    }
    plug_in(1, &hubs[0]);
    look_around();
    CHECK(num_open == 6);
    pull_out(&hubs[0]);
    look_around();
    CHECK(num_open == 0 && pieces == before);
}

static bool read_back(const char* drive, const char* path, const uint8_t* wanted, uint32_t size) {
    static uint8_t data[512];
    struct Drive* found = drives_find(drive);
    struct FatEntry entry;
    struct FatFile file;
    uint32_t length, done = 0;

    if (found == NULL || fat_find(&found->volume, path, &entry) != FAT_OK || entry.size != size) return false;
    fat_open(&found->volume, &entry, &file);
    while (fat_read(&file, data, &length) == FAT_OK && length > 0) {
        if (memcmp(data, wanted + done, length) != 0) return false;
        done += length;
    }
    return done == size;
}

static void test_drives() {
    static uint8_t data[100000];
    struct Fake* stick = make_drive(false);
    struct Fake* parts = make_drive(true);

    for (size_t i = 0; i < sizeof(data); i++) data[i] = rand();
    CHECK(drives_count() == 2 && drives_disk_count() == 1);
    plug_in(1, stick);
    plug_in(4, parts);
    look_around();
    CHECK(drives_count() == 5 && drives_disk_count() == 3 && strcmp(drives_get(2)->name, "usb0") == 0 && strcmp(drives_get(4)->name, "usb2") == 0);
    CHECK(strcmp(drives_get_disk(1)->name, "Folf Stick 3") == 0);

    CHECK(fat_write_whole(&drives_find("usb0")->volume, "/one", data, sizeof(data)) == FAT_OK);
    CHECK(fat_write_whole(&drives_find("usb2")->volume, "/two", data, 5000) == FAT_OK);
    CHECK(read_back("usb0", "/one", data, sizeof(data)) && read_back("usb2", "/two", data, 5000) && !read_back("usb1", "/two", data, 5000));
    CHECK(drives_get_disk(1)->flush(drives_get_disk(1)));

    // the old ones must fail, and never touch what is plugged in next
    struct Drive* old = drives_find("usb0");
    struct BlockDevice* old_disk = drives_get_disk(1);
    struct Drive* kept = drives_find("usb1");
    pull_out(stick);
    look_around();
    CHECK(drives_count() == 4 && drives_disk_count() == 2 && drives_find("usb0") == NULL && drives_find("usb1") == kept);
    struct Fake* other = make_drive(false);
    plug_in(2, other);
    look_around();
    CHECK(drives_find("usb0") != NULL && drives_find("usb0") != old && drives_find("usb0")->id != old->id);
    uint8_t* before = malloc(DISK_SECTORS * 512);
    memcpy(before, other->sectors, DISK_SECTORS * 512);
    struct FatEntry entry;
    CHECK(fat_write_whole(&old->volume, "/three", data, 5000) == FAT_DEVICE_ERROR);
    if (fat_find(&old->volume, "/one", &entry) == FAT_OK) { // it may remember some names
        struct FatFile file;
        uint32_t length;
        fat_open(&old->volume, &entry, &file);
        CHECK(fat_read(&file, data + 50000, &length) != FAT_OK);
    }
    CHECK(!old_disk->write(old_disk, 5, data) && !old_disk->read(old_disk, 5, data + 50000) && !old_disk->flush(old_disk));
    CHECK(memcmp(before, other->sectors, DISK_SECTORS * 512) == 0);
    CHECK(!read_back("usb0", "/one", data, sizeof(data)));
    plug_in(1, stick);
    look_around();
    CHECK(read_back("usb3", "/one", data, sizeof(data)));

    // some transfers go wrong, but not for long
    problems = 60;
    for (int i = 0; i < 20; i++) {
        fat_write_whole(&drives_find("usb3")->volume, "/four", data, 20000 + i);
        if (fat_find(&drives_find("usb3")->volume, "/four", &entry) == FAT_OK) fat_remove(&drives_find("usb3")->volume, &entry);
    }
    problems = 0;
    CHECK(read_back("usb3", "/one", data, sizeof(data)));
    pull_out(stick); pull_out(other); pull_out(parts);
    look_around();
    CHECK(drives_count() == 2 && drives_disk_count() == 1 && num_open == 0);

    // pulled out at any moment, while it starts or is being written
    for (int i = 0; i < 600; i++) {
        struct Fake* fake = i % 2 ? stick : parts;
        fake->sense = i % 3 == 0 ? 2 : 6;
        pulled_later = fake;
        pull_after = i % 300;
        plug_in(1 + i % 4, fake);
        look_around();
        if (drives_find("usb0") != NULL) {
            fat_write_whole(&drives_find("usb0")->volume, "/five", data, 30000);
        }
        pulled_later = NULL;
        pull_out(fake);
        look_around();
        CHECK(drives_count() == 2 && drives_disk_count() == 1 && num_open == 0);
    }

    // every part of a disk can be made again, also with a stick in it
    plug_in(1, parts);
    look_around();
    drives_init();
    CHECK(drives_count() == 4 && strcmp(drives_get(0)->name, "ram") == 0 && strcmp(drives_get(1)->name, "hd0") == 0 && strcmp(drives_get(3)->name, "usb1") == 0);
    pull_out(parts);
    look_around();
}

#ifdef USB_2
// The controller itself disappears. Nothing may hang, and no memory may be used again.
static void test_dead() {
    static struct Fake hub = { .kind = FAKE_HUB, .speed = USB_HIGH_SPEED }, keyboard = { .kind = FAKE_KEYBOARD, .speed = USB_LOW_SPEED };
    struct Fake* stick = make_drive(false);
    hub.ports[2] = &keyboard;
    plug_in(1, &hub); plug_in(3, stick);
    look(1); look(1);
    CHECK(num_open == 3);
    is_dead = true;
    for (int i = 0; i < 3; i++) { look(1); usb_tick(); usb_input_update(); }
    CHECK(usb_next(&(int) { 0 }) == NULL);
}
#endif

// ---- Network cards ----

static uint32_t receive_soon(struct NetworkCard* card, uint8_t* data) {
    for (int i = 0; i < 50; i++) { uint32_t length = card->receive(card, data); if (length > 0) return length; }
    return 0;
}

static uint32_t add_block(uint8_t* block, uint8_t packets[][1514], const uint32_t* lengths, int count) {
    // two lists, and the first one at the end
    uint32_t place = 12 + 8 + 4 * 4 + 4, lists[2] = { 0, 12 };
    memset(block, 0, 16384);
    memcpy(block, "NCMH", 4); block[4] = 12;
    for (int i = 0; i < count; i++) {
        bool is_second = i >= count - 3;
        if (i == 0) { lists[0] = 12 + 32; place = lists[0] + 12 + 4 * count; }
        uint8_t* entry = block + lists[is_second ? 1 : 0] + 8 + 4 * (is_second ? i - (count - 3) : i);
        place += rand() % 4;
        entry[0] = place; entry[1] = place >> 8; entry[2] = lengths[i]; entry[3] = lengths[i] >> 8;
        memcpy(block + place, packets[i], lengths[i]);
        place += lengths[i];
    }
    // lists must go up, so the one that is first in memory comes first
    for (int i = 0; i < 2; i++) { uint8_t* list = block + lists[i]; memcpy(list, "NCM0", 4); int size = 12 + 4 * (i ? 3 : count - 3); list[4] = size; list[5] = size >> 8; }
    block[lists[1] + 6] = lists[0]; block[10] = lists[1];
    block[8] = place; block[9] = place >> 8;
    return place;
}

static void test_network() {
    static uint8_t packets[12][1514], block[16384], data[RECEIVE_SIZE];
    uint32_t lengths[12];
    int before = pieces;
    for (int kind = 0; kind < 4; kind++) {
        struct Fake fake = { .kind = FAKE_NETWORK, .speed = kind < 2 ? USB_HIGH_SPEED : USB_SUPER_SPEED, .has_blocks = kind % 2 };
        plug_in(1, &fake);
        look_around();
        CHECK(num_cards == 1 && fake.is_on);
        struct NetworkCard* card = network_cards[0];
        CHECK(memcmp(card->mac, "\x02\x00\xC0\xFF\xEE\x01", 6) == 0 && strcmp(card->name, "USB: Fox?") == 0);
        int position = 0; CHECK(usb_next(&position)->kinds == USB_NETWORK);

        // the cable
        CHECK(!card->has_link(card));
        send(&fake, (uint8_t[]) { 0xA1, 0, 1, 0, 0, 0, 0, 0 }, 8); CHECK(card->has_link(card));
        send(&fake, (uint8_t[]) { 0xA1, 0, 0, 0, 0, 0, 0, 0 }, 8); now += 5000; CHECK(!card->has_link(card));
        send(&fake, (uint8_t[]) { 0xA1, 0x2A, 0, 0, 0, 0, 8, 0 }, 8); CHECK(!card->has_link(card)); // the speed
        send(&fake, (uint8_t[]) { 0xA1, 0, 1, 0, 0, 0, 0, 0 }, 8); CHECK(card->has_link(card));

        for (int i = 0; i < 400; i++) {
            uint32_t length = i < 4 ? (uint32_t[]) { 512, 1024, 1514, 60 }[i] : 60u + rand() % 1455;
            for (uint32_t j = 0; j < length; j++) packets[0][j] = rand();
            problems = i % 50 == 49 ? 4 : 0;
            int count = fake.num_sent;
            bool is_sent = card->send(card, packets[0], length);
            for (int j = 0; j < 20 && fake.num_sent == count; j++) timer_ms();
            if (problems == 0) CHECK(is_sent && fake.num_sent == count + 1 && fake.sent_length >= length && fake.sent_length <= length + 1 && memcmp(fake.sent, packets[0], length) == 0);
            problems = 0;
        }
        CHECK(!card->send(card, packets[0], 1515) && !card->send(card, packets[0], 0));
        for (int i = 0; i < 300; i++) {
            int count = fake.has_blocks ? 4 + rand() % 6 : 1;
            for (int j = 0; j < count; j++) { lengths[j] = 60 + rand() % 1455; for (uint32_t k = 0; k < lengths[j]; k++) packets[j][k] = rand(); }
            if (fake.has_blocks) fake.block_length = add_block(block, packets, lengths, count);
            else { memcpy(block, packets[0], lengths[0]); fake.block_length = lengths[0]; }
            fake.block = block;
            for (int j = 0; j < count; j++) { int k = !fake.has_blocks ? 0 : j < 3 ? count - 3 + j : j - 3; CHECK(receive_soon(card, data) == lengths[k] && memcmp(data, packets[k], lengths[k]) == 0); }
            CHECK(card->receive(card, data) == 0);
        }
        // damaged blocks
        for (int i = 0; i < 3000 && fake.has_blocks; i++) {
            for (int j = 0; j < 9; j++) lengths[j] = 60 + rand() % 400;
            fake.block_length = add_block(block, packets, lengths, 4 + rand() % 6);
            for (int j = rand() % 5; j >= 0; j--) block[rand() % 100] = rand() % 2 ? rand() % 64 : rand();
            if (rand() % 3 == 0) fake.block_length = rand() % 200;
            fake.block = block;
            for (int j = 0; j < 100 && (fake.block != NULL || j < 50); j++) CHECK(card->receive(card, data) <= RECEIVE_SIZE);
        }
        problems = 0;

        // pulled out, also in the middle of something
        if (kind % 2) { pulled_later = &fake; pull_after = 1; } else pull_out(&fake);
        for (int i = 0; i < 30; i++) { card->send(card, packets[0], 100); card->receive(card, data); card->has_link(card); }
        if (pulled_later != NULL) { pulled_later = NULL; pull_out(&fake); }
        look_around();
        CHECK(num_cards == 0 && num_open == 0 && !card->has_link(card) && !card->send(card, packets[0], 100) && card->receive(card, data) == 0);
    }

    // two at once is the most
    struct Fake many[3];
    for (int i = 0; i < 3; i++) { many[i] = (struct Fake) { .kind = FAKE_NETWORK, .speed = USB_HIGH_SPEED }; plug_in(i + 1, &many[i]); }
    look_around(); CHECK(num_cards == 2 && num_open == 3);
    for (int i = 0; i < 3; i++) pull_out(&many[i]);
    look_around(); CHECK(num_cards == 0);

    // and those that say strange things
    int num_used = 0;
    for (int i = 0; i < 3000; i++) {
        struct Fake fake = { .kind = FAKE_NETWORK, .speed = USB_HIGH_SPEED + rand() % 2, .has_blocks = rand() % 2, .is_strange = true };
        plug_in(1, &fake);
        for (int j = 0; j < 3; j++) look(1);
        num_used += num_cards;
        for (int j = 0; j < 5 && num_cards > 0; j++) { network_cards[0]->send(network_cards[0], packets[0], 60 + rand() % 1000); network_cards[0]->receive(network_cards[0], data); }
        pull_out(&fake);
        look(1);
        CHECK(num_cards == 0 && num_open == 0);
    }
    CHECK(num_used > 300 && pieces == before);
}

int main() {
    srand(1);
    test_messages();
    drives_init();
    usb_start();
#ifdef USB_2
    test_usb_2();
#endif
    test_input();
    test_drives();

    // devices that say anything at all
    int before = pieces;
    for (int i = 0; i < 3000; i++) {
        struct Fake fake = { .kind = FAKE_RANDOM, .speed = 1 + rand() % 4 };
        plug_in(1, &fake);
        for (int j = 0; j < 3; j++) look(1);
        pull_out(&fake);
        look(1);
        CHECK(num_open == 0 && drives_count() == 2 && keyboards == 0 && mice == 0);
    }
    CHECK(pieces == before);
    test_network();
#ifdef USB_2
    test_dead();
#endif
    printf("All USB tests passed\n");
    return 0;
}
