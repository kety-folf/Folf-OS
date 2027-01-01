#include "e1000.h"
#include "paging.h"
#include "pci.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

#define VENDOR_INTEL 0x8086
#define CARD_SIZE 0x20000

// Controls, as offsets into the card's memory
#define REG_CONTROL 0x0000
#define REG_STATUS 0x0008
#define REG_INTERRUPT_CAUSE 0x00C0
#define REG_INTERRUPT_OFF 0x00D8
#define REG_RECEIVE_CONTROL 0x0100
#define REG_SEND_CONTROL 0x0400
#define REG_SEND_GAP 0x0410
#define REG_RECEIVE_BASE 0x2800
#define REG_SEND_BASE 0x3800
#define REG_MULTICAST 0x5200
#define REG_MAC_LOW 0x5400
#define REG_MAC_HIGH 0x5404

// Offsets from REG_RECEIVE_BASE or REG_SEND_BASE
#define RING_ADDRESS_LOW 0x00
#define RING_ADDRESS_HIGH 0x04
#define RING_LENGTH 0x08
#define RING_HEAD 0x10
#define RING_TAIL 0x18

#define CONTROL_LINK_RESET (1u << 3)
#define CONTROL_AUTO_SPEED (1u << 5)
#define CONTROL_LINK_UP (1u << 6)
#define CONTROL_INVERT_SIGNAL (1u << 7)
#define CONTROL_RESET (1u << 26)
#define CONTROL_PHY_RESET (1u << 31)
#define STATUS_LINK_UP (1u << 1)

#define RECEIVE_ENABLE (1u << 1)
#define RECEIVE_BROADCAST (1u << 15)
#define RECEIVE_REMOVE_CHECKSUM (1u << 26)
#define SEND_ENABLE (1u << 1)
#define SEND_PAD_SHORT (1u << 3)
#define SEND_RETRIES (15u << 4)
#define SEND_COLLISION_DISTANCE (64u << 12)

#define DONE 0x01
#define END_OF_PACKET 0x02
#define COMMAND_SEND (0x01 | 0x02 | 0x08) // whole packet, add checksum, report when done

// The card reads and writes these lists by itself. Each entry points to a
// buffer, and the card marks it as done when the buffer is full or sent.
#define NUM_RECEIVE 64 // more than TCP lets the other side send at once
#define NUM_SEND 8

struct ReceiveEntry {
    uint64_t address;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
} __attribute__((packed));

struct SendEntry {
    uint64_t address;
    uint16_t length;
    uint8_t checksum_offset;
    uint8_t command;
    uint8_t status;
    uint8_t checksum_start;
    uint16_t special;
} __attribute__((packed));

static volatile struct ReceiveEntry receive_ring[NUM_RECEIVE] __attribute__((aligned(128)));
static volatile struct SendEntry send_ring[NUM_SEND] __attribute__((aligned(128)));
static uint8_t receive_buffers[NUM_RECEIVE][RECEIVE_SIZE] __attribute__((aligned(16)));
static uint8_t send_buffers[NUM_SEND][RECEIVE_SIZE] __attribute__((aligned(16)));
static uint32_t next_receive = 0;
static uint32_t next_send = 0;

static uint64_t base = 0;
static struct NetworkCard card;

static uint32_t read_reg(uint32_t reg) {
    return *(volatile uint32_t*) (base + reg);
}

static void write_reg(uint32_t reg, uint32_t value) {
    *(volatile uint32_t*) (base + reg) = value;
}

// Stop the compiler from moving buffer copies past the lines around this.
static void barrier() {
    __asm__ volatile ("" : : : "memory");
}

static void wait_ms(uint64_t time) {
    uint64_t start = timer_ms();

    while (timer_ms() - start <= time) {
        timer_rest();
    }
}

static bool e1000_has_link() {
    return read_reg(REG_STATUS) & STATUS_LINK_UP;
}

static bool e1000_send(const uint8_t* data, uint32_t length) {
    volatile struct SendEntry* entry = &send_ring[next_send];
    uint64_t start = timer_ms();

    if (length == 0 || length > FRAME_SIZE) {
        return false;
    }

    // wait for an old packet to leave if the list is full
    while (!(entry->status & DONE)) {
        if (timer_ms() - start > 100) {
            return false;
        }
        timer_rest();
    }

    memcpy(send_buffers[next_send], data, length);
    entry->length = length;
    entry->status = 0;
    entry->command = COMMAND_SEND;
    barrier();

    next_send = (next_send + 1) % NUM_SEND;
    write_reg(REG_SEND_BASE + RING_TAIL, next_send);
    return true;
}

static uint32_t e1000_receive(uint8_t data[RECEIVE_SIZE]) {
    while (receive_ring[next_receive].status & DONE) {
        volatile struct ReceiveEntry* entry = &receive_ring[next_receive];
        uint32_t length = entry->length;

        // skip damaged packets, and big ones split over several buffers
        bool is_good = (entry->status & END_OF_PACKET) && entry->errors == 0 && length <= RECEIVE_SIZE;
        barrier();
        if (is_good) {
            memcpy(data, receive_buffers[next_receive], length);
        }

        // give the buffer back to the card
        barrier();
        entry->status = 0;
        write_reg(REG_RECEIVE_BASE + RING_TAIL, next_receive);
        next_receive = (next_receive + 1) % NUM_RECEIVE;

        if (is_good && length > 0) {
            return length;
        }
    }

    return 0;
}

static void set_ring(uint32_t ring, volatile void* address, uint32_t length) {
    write_reg(ring + RING_ADDRESS_LOW, (uint64_t) address & 0xFFFFFFFF);
    write_reg(ring + RING_ADDRESS_HIGH, (uint64_t) address >> 32);
    write_reg(ring + RING_LENGTH, length);
    write_reg(ring + RING_HEAD, 0);
    write_reg(ring + RING_TAIL, 0);
}

static bool start_card() {
    write_reg(REG_INTERRUPT_OFF, 0xFFFFFFFF);
    write_reg(REG_RECEIVE_CONTROL, 0);
    write_reg(REG_SEND_CONTROL, 0);
    write_reg(REG_CONTROL, read_reg(REG_CONTROL) | CONTROL_RESET);
    wait_ms(20);
    if (read_reg(REG_CONTROL) & CONTROL_RESET) {
        return false; // it never came back
    }

    // we look for packets ourselves instead of using interrupts
    write_reg(REG_INTERRUPT_OFF, 0xFFFFFFFF);
    read_reg(REG_INTERRUPT_CAUSE);

    uint32_t control = read_reg(REG_CONTROL);
    control &= ~(CONTROL_LINK_RESET | CONTROL_INVERT_SIGNAL | CONTROL_PHY_RESET);
    write_reg(REG_CONTROL, control | CONTROL_AUTO_SPEED | CONTROL_LINK_UP);

    // the card loads its own address after a reset
    uint32_t low = read_reg(REG_MAC_LOW);
    uint32_t high = read_reg(REG_MAC_HIGH);
    if (low == 0 && (high & 0xFFFF) == 0) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        card.mac[i] = low >> (8 * i);
    }
    card.mac[4] = high;
    card.mac[5] = high >> 8;
    write_reg(REG_MAC_HIGH, high | 1u << 31); // accept packets for this address

    for (uint32_t i = 0; i < 128; i++) {
        write_reg(REG_MULTICAST + i * 4, 0);
    }

    for (uint32_t i = 0; i < NUM_RECEIVE; i++) {
        receive_ring[i].address = (uint64_t) receive_buffers[i];
        receive_ring[i].status = 0;
    }
    for (uint32_t i = 0; i < NUM_SEND; i++) {
        send_ring[i].address = (uint64_t) send_buffers[i];
        send_ring[i].status = DONE;
    }
    barrier();

    set_ring(REG_RECEIVE_BASE, receive_ring, sizeof(receive_ring));
    write_reg(REG_RECEIVE_CONTROL, RECEIVE_ENABLE | RECEIVE_BROADCAST | RECEIVE_REMOVE_CHECKSUM);
    write_reg(REG_RECEIVE_BASE + RING_TAIL, NUM_RECEIVE - 1);

    set_ring(REG_SEND_BASE, send_ring, sizeof(send_ring));
    write_reg(REG_SEND_GAP, 10 | 8 << 10 | 6 << 20); // the values Intel recommends
    write_reg(REG_SEND_CONTROL, SEND_ENABLE | SEND_PAD_SHORT | SEND_RETRIES | SEND_COLLISION_DISTANCE);

    return true;
}

static const char* model_name(uint16_t device) {
    switch (device) {
        case 0x1004: return "Intel 82543GC (e1000)";
        case 0x100E: return "Intel 82540EM (e1000)";
        case 0x100F: return "Intel 82545EM (e1000)";
        case 0x10D3: return "Intel 82574L (e1000e)";
        default: return NULL;
    }
}

struct NetworkCard* e1000_find() {
    struct PciDevice device;
    uint32_t position = 0;

    while (pci_next(&position, &device)) {
        card.name = model_name(device.device);
        if (device.vendor != VENDOR_INTEL || card.name == NULL) {
            continue;
        }

        base = pci_memory_address(&device, 0);
        if (base == 0 || !paging_add_device(base, CARD_SIZE)) {
            continue;
        }

        pci_enable(&device);
        if (start_card()) {
            card.has_link = e1000_has_link;
            card.send = e1000_send;
            card.receive = e1000_receive;
            return &card;
        }
    }

    return NULL;
}
