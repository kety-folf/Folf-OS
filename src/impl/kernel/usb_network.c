#include "interrupts.h"
#include "net.h"
#include "string.h"
#include "timer.h"
#include "usb_controller.h"
#include "usb_drivers.h"

#include <stddef.h>

// Network cards with USB. Most of them, and docks and phones, know one of two ways that are the
// same for all: ECM moves one packet at a time, and NCM puts several in a block.

#define MOST_CARDS 2
#define BLOCK_SIZE 16384
#define MOST_PROBLEMS 10 // in a row, and then we stop
#define TIME_SEND 100 // ms
#define TIME_QUIET 2000 // until we think that a card never tells about its cable

#define SUBCLASS_ECM 0x06
#define SUBCLASS_NCM 0x0D
#define ABOUT_CLASS 0x24
#define ABOUT_PARTS 0x06
#define ABOUT_CARD 0x0F

#define TO_INTERFACE 0x01
#define TO_ENDPOINT 0x02
#define TO_CARD 0x21
#define FROM_CARD 0xA1
#define CLEAR_FEATURE 1
#define GET_DESCRIPTOR 6
#define SET_INTERFACE 11
#define SET_FILTER 0x43
#define GET_BLOCK_RULES 0x80
#define SET_BLOCK_SIZE 0x86
#define ABOUT_TEXT 3
#define ENGLISH 0x0409
#define FILTER_NORMAL (1 << 1 | 1 << 2 | 1 << 3) // all groups (for IPv6), our own address and broadcasts
#define MESSAGE_CABLE 0x00
#define BLOCK_RULES_SIZE 28

#define BLOCK_MARK 0x484D434E // NCMH
#define LIST_MARK 0x304D434E // NCM0
#define BLOCK_HEADER_SIZE 12
#define LIST_HEADER_SIZE 8
#define LIST_SIZE 16 // with one packet, and zeros at the end

struct UsbCard {
    struct NetworkCard card; // must be first
    struct UsbDevice* volatile device; // NULL if this isn't used
    uint8_t control; // its two interfaces
    uint8_t data;
    struct UsbPipe* in;
    struct UsbPipe* out;
    struct UsbPipe* messages; // or NULL
    uint16_t messages_size;
    uint64_t started_at;
    bool is_cable_known;
    bool has_cable;
    bool is_busy; // packets came a moment ago, so wait a little for more
    int problems;
    char name[48];

    uint8_t which; // the buffer that the card writes to now
    const uint8_t* block; // with packets that nobody has taken yet, or NULL
    uint32_t block_length;

    // only for NCM
    bool has_blocks;
    uint32_t list; // where in the block, or 0
    uint32_t entry; // in that list
    uint16_t number;
    uint16_t list_alignment;
    uint16_t packet_divisor;
    uint16_t packet_remainder;
};

static struct UsbCard cards[MOST_CARDS];

// They must not cross a multiple of 64 KB.
static struct {
    uint8_t in[2][BLOCK_SIZE];
    uint8_t out[BLOCK_SIZE];
    uint8_t unused[BLOCK_SIZE];
} buffers[MOST_CARDS] __attribute__((aligned(65536)));

static uint16_t get16(const uint8_t* data) {
    return data[0] | data[1] << 8;
}

static uint32_t get32(const uint8_t* data) {
    return get16(data) | (uint32_t) get16(data + 2) << 16;
}

static void put16(uint8_t* data, uint16_t value) {
    data[0] = value;
    data[1] = value >> 8;
}

static void put32(uint8_t* data, uint32_t value) {
    put16(data, value);
    put16(data + 2, value >> 16);
}

// ---- Transfers ----

static void listen(struct UsbPipe* pipe, void* data, uint32_t length) {
    bool were_enabled = interrupts_disable();

    controller_lock();
    controller_listen(pipe, data, length);
    controller_unlock();
    if (were_enabled) {
        interrupts_enable();
    }
}

static bool is_done(const struct UsbPipe* pipe) {
    if (!controller_is_heard(pipe)) {
        bool were_enabled = interrupts_disable();

        controller_lock();
        controller_poll();
        controller_unlock();
        if (were_enabled) {
            interrupts_enable();
        }
    }
    return controller_is_heard(pipe);
}

// False if there is no hope.
static bool repair(struct UsbCard* usb, struct UsbPipe* pipe) {
    if (++usb->problems > MOST_PROBLEMS) {
        return false;
    }
    controller_control(usb->device, (struct UsbRequest) { .type = TO_ENDPOINT, .request = CLEAR_FEATURE, .index = pipe->address });
    return controller_clean(pipe);
}

static uint8_t* message_buffer(const struct UsbCard* usb) {
    return usb->device->buffer + USB_DRIVER_BUFFER + (usb->messages - usb->device->pipes) * USB_PIPE_BUFFER;
}

// ---- Is there a cable? ----

static void take_messages(struct UsbCard* usb) {
    if (usb->messages == NULL || !controller_is_heard(usb->messages)) {
        return;
    }
    const uint8_t* message = message_buffer(usb);
    int length = controller_heard(usb->messages, usb->messages_size);

    if (length < 0) {
        if (!repair(usb, usb->messages)) {
            usb->messages = NULL;
            return;
        }
    } else if (length >= 8 && message[0] == FROM_CARD && message[1] == MESSAGE_CABLE) {
        usb->is_cable_known = true;
        usb->has_cable = message[2] != 0;
    }
    listen(usb->messages, message_buffer(usb), usb->messages_size);
}

static bool has_link(struct NetworkCard* card) {
    struct UsbCard* usb = (struct UsbCard*) card;

    if (usb->device == NULL || usb->problems > MOST_PROBLEMS) {
        return false;
    }
    take_messages(usb);
    return usb->is_cable_known ? usb->has_cable : usb->messages == NULL || timer_ms() - usb->started_at > TIME_QUIET;
}

// ---- Sending ----

static uint32_t align(uint32_t place, uint32_t divisor, uint32_t remainder) {
    return place + (divisor + remainder - place % divisor) % divisor;
}

// Put a packet into a block of its own. Returns the length of the block.
static uint32_t make_block(struct UsbCard* usb, uint8_t* block, const uint8_t* data, uint32_t length) {
    uint32_t list = align(BLOCK_HEADER_SIZE, usb->list_alignment, 0);
    uint32_t place = align(list + LIST_SIZE, usb->packet_divisor, usb->packet_remainder);

    memset(block, 0, place);
    put32(block, BLOCK_MARK);
    put16(block + 4, BLOCK_HEADER_SIZE);
    put16(block + 6, usb->number++);
    put16(block + 8, place + length);
    put16(block + 10, list);
    put32(block + list, LIST_MARK);
    put16(block + list + 4, LIST_SIZE);
    put16(block + list + 8, place);
    put16(block + list + 10, length);
    memcpy(block + place, data, length);
    return place + length;
}

static bool send(struct NetworkCard* card, const uint8_t* data, uint32_t length) {
    struct UsbCard* usb = (struct UsbCard*) card;
    uint8_t* buffer = buffers[usb - cards].out;
    uint64_t start = timer_ms();

    if (length == 0 || length > FRAME_SIZE) {
        return false;
    }
    while (usb->device != NULL && !is_done(usb->out)) {
        if (timer_ms() - start > TIME_SEND) {
            return false;
        }
        timer_rest();
    }
    if (usb->device == NULL || (controller_heard(usb->out, 0) < 0 && !repair(usb, usb->out))) {
        return false;
    }

    if (usb->has_blocks) {
        length = make_block(usb, buffer, data, length);
    } else {
        memcpy(buffer, data, length);
    }
    // the end of a packet is where less comes than fits
    if (length % usb->out->packet_size == 0) {
        buffer[length++] = 0;
        if (usb->has_blocks) {
            put16(buffer + 8, length);
        }
    }
    listen(usb->out, buffer, length);
    return true;
}

// ---- Receiving ----

// Look at what the card has sent, and let it go on with the other buffer.
static bool take_block(struct UsbCard* usb) {
    int length = controller_heard(usb->in, BLOCK_SIZE);

    if (length < 0) {
        if (!repair(usb, usb->in)) {
            return false;
        }
    } else {
        usb->problems = 0;
        usb->block = buffers[usb - cards].in[usb->which];
        usb->block_length = length;
        usb->which = !usb->which;
        usb->list = 0;
    }
    listen(usb->in, buffers[usb - cards].in[usb->which], BLOCK_SIZE);
    return length >= 0;
}

static bool start_list(struct UsbCard* usb, uint32_t place) {
    // each list must be after the one before, or this would never end
    if (place <= usb->list || place + LIST_HEADER_SIZE > usb->block_length || (get32(usb->block + place) & 0xFEFFFFFF) != LIST_MARK) {
        return false;
    }
    usb->list = place;
    usb->entry = LIST_HEADER_SIZE;
    return true;
}

// The next packet of a block with several. NULL at the end.
static const uint8_t* next_in_block(struct UsbCard* usb, uint32_t* length) {
    const uint8_t* block = usb->block;

    if (usb->list == 0 && (usb->block_length < BLOCK_HEADER_SIZE || get32(block) != BLOCK_MARK || !start_list(usb, get16(block + 10)))) {
        return NULL;
    }
    while (true) {
        uint32_t entry = usb->list + usb->entry;
        uint32_t place = 0;

        if (usb->entry + 4 <= get16(block + usb->list + 4) && entry + 4 <= usb->block_length) {
            place = get16(block + entry);
            *length = get16(block + entry + 2);
            usb->entry += 4;
        }
        if (place == 0 || *length == 0) {
            if (!start_list(usb, get16(block + usb->list + 6))) {
                return NULL;
            }
        } else if (place + *length <= usb->block_length) {
            return block + place;
        }
    }
}

static const uint8_t* next_packet(struct UsbCard* usb, uint32_t* length) {
    const uint8_t* packet = usb->block;

    if (packet == NULL) {
        return NULL;
    }
    if (usb->has_blocks) {
        packet = next_in_block(usb, length);
    } else {
        *length = usb->block_length;
    }
    if (packet == NULL || !usb->has_blocks) {
        usb->block = NULL;
    }
    return packet;
}

static uint32_t receive(struct NetworkCard* card, uint8_t data[RECEIVE_SIZE]) {
    struct UsbCard* usb = (struct UsbCard*) card;
    uint64_t start = timer_ms();

    if (usb->device == NULL || usb->problems > MOST_PROBLEMS) {
        return 0;
    }
    take_messages(usb);
    while (true) {
        uint32_t length = 0;
        const uint8_t* packet = next_packet(usb, &length);

        if (packet != NULL) {
            if (length > 0 && length <= RECEIVE_SIZE) {
                memcpy(data, packet, length);
                usb->is_busy = true;
                return length;
            }
            continue;
        }
        // in a download, the next one is here long before the next ms
        while (!is_done(usb->in)) {
            if (!usb->is_busy || timer_ms() != start) {
                usb->is_busy = false;
                return 0;
            }
            __asm__ volatile ("pause");
        }
        if (!take_block(usb)) {
            return 0;
        }
    }
}

// ---- Starting ----

bool usb_network_knows(const struct UsbInterface* interface) {
    return interface->subclass == SUBCLASS_ECM || interface->subclass == SUBCLASS_NCM;
}

// Find something that the card says about itself, or NULL.
static const uint8_t* find_about(const struct UsbInterface* interface, uint8_t what, uint8_t size) {
    for (uint32_t place = 0; place + 3 <= interface->size && interface->details[place] >= 2; place += interface->details[place]) {
        const uint8_t* part = interface->details + place;

        if (part[1] == ABOUT_CLASS && part[2] == what && part[0] >= size && place + part[0] <= interface->size) {
            return part;
        }
    }
    return NULL;
}

// Its address is a text with 12 digits, and 2 bytes for each.
static bool read_mac(struct UsbDevice* device, uint8_t number, uint8_t mac[6]) {
    int length = controller_control(device, (struct UsbRequest) {
        .type = USB_IN, .request = GET_DESCRIPTOR, .value = ABOUT_TEXT << 8 | number, .index = ENGLISH, .length = 26,
    });

    memset(mac, 0, 6);
    for (int i = 0; i < 12 && length >= 26; i++) {
        char digit = to_lower(device->buffer[2 + i * 2]);
        int value = digit >= '0' && digit <= '9' ? digit - '0' : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : -1;

        if (value < 0) {
            return false;
        }
        mac[i / 2] = mac[i / 2] << 4 | value;
    }
    return length >= 26 && !(mac[0] & 1);
}

// How big can a block be, and where must packets be in it?
static bool agree_on_blocks(struct UsbDevice* device, struct UsbCard* usb) {
    int length = controller_control(device, (struct UsbRequest) {
        .type = FROM_CARD, .request = GET_BLOCK_RULES, .index = usb->control, .length = BLOCK_RULES_SIZE,
    });
    if (length < BLOCK_RULES_SIZE) {
        return false;
    }
    uint32_t most = get32(device->buffer + 4);
    usb->packet_divisor = get16(device->buffer + 20);
    usb->packet_remainder = get16(device->buffer + 22);
    usb->list_alignment = get16(device->buffer + 24);
    if (usb->packet_divisor == 0 || usb->packet_divisor > 4096 || usb->packet_remainder >= usb->packet_divisor
        || usb->list_alignment == 0 || usb->list_alignment > 4096) {
        usb->packet_divisor = usb->list_alignment = 4;
        usb->packet_remainder = 0;
    }
    if (most <= BLOCK_SIZE) {
        return true;
    }
    put32(device->buffer, BLOCK_SIZE);
    return controller_control(device, (struct UsbRequest) { .type = TO_CARD, .request = SET_BLOCK_SIZE, .index = usb->control, .length = 4 }) >= 0;
}

static bool open_pipes(struct UsbDevice* device, struct UsbCard* usb, const struct UsbInterface* control, const struct UsbInterface* data) {
    struct UsbEndpoint in;
    struct UsbEndpoint out;
    struct UsbEndpoint messages;

    if (!usb_find_endpoint(data, USB_BULK, true, &in) || !usb_find_endpoint(data, USB_BULK, false, &out)
        || in.packet_size == 0 || out.packet_size == 0
        || (usb->in = controller_open(device, &in)) == NULL || (usb->out = controller_open(device, &out)) == NULL) {
        return false;
    }
    if (usb_find_endpoint(control, USB_INTERRUPT, true, &messages) && messages.packet_size > 0 && messages.packet_size <= USB_PIPE_BUFFER) {
        usb->messages = controller_open(device, &messages);
        usb->messages_size = messages.packet_size;
    }
    return true;
}

static void set_name(struct UsbCard* usb, const struct UsbDevice* device) {
    const char* name = device->name[0] != '\0' ? device->name : "network card";

    memcpy(usb->name, "USB: ", 5);
    memcpy(usb->name + 5, name, strlen(name) + 1);
    usb->card.name = usb->name;
}

bool usb_network_start(struct UsbDevice* device, const struct UsbInterface* interface) {
    const uint8_t* parts = find_about(interface, ABOUT_PARTS, 5);
    const uint8_t* about = find_about(interface, ABOUT_CARD, 4);
    struct UsbInterface data;
    struct UsbCard* usb = NULL;

    for (int i = 0; i < MOST_CARDS && usb == NULL; i++) {
        usb = cards[i].device == NULL ? &cards[i] : NULL;
    }
    if (usb == NULL || !usb_network_knows(interface) || about == NULL
        || !usb_find_data_interface(interface, parts != NULL ? parts[4] : interface->number + 1, &data)) {
        return false;
    }

    *usb = (struct UsbCard) {
        .card = { .has_link = has_link, .send = send, .receive = receive },
        .control = interface->number, .data = data.number, .has_blocks = interface->subclass == SUBCLASS_NCM,
        .started_at = timer_ms(),
    };
    set_name(usb, device);
    if (!read_mac(device, about[3], usb->card.mac) || (usb->has_blocks && !agree_on_blocks(device, usb))) {
        return false;
    }
    if (data.setting != 0 && controller_control(device, (struct UsbRequest) {
        .type = TO_INTERFACE, .request = SET_INTERFACE, .value = data.setting, .index = data.number }) < 0) {
        return false;
    }
    if (!open_pipes(device, usb, interface, &data)) {
        return false;
    }
    // some don't know this, and then send everything
    controller_control(device, (struct UsbRequest) { .type = TO_CARD, .request = SET_FILTER, .value = FILTER_NORMAL, .index = usb->control });

    usb->device = device;
    listen(usb->in, buffers[usb - cards].in[0], BLOCK_SIZE);
    if (usb->messages != NULL) {
        listen(usb->messages, message_buffer(usb), usb->messages_size);
    }
    if (!net_add_card(&usb->card)) {
        usb->device = NULL;
        return false;
    }
    return true;
}

void usb_network_remove(struct UsbDevice* device) {
    for (int i = 0; i < MOST_CARDS; i++) {
        if (cards[i].device == device) {
            cards[i].device = NULL;
            net_forget_card(&cards[i].card);
        }
    }
}
