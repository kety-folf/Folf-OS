#include "memory.h"
#include "network_drivers.h"
#include "pages.h"
#include "paging.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// Nearly all Intel cards for cables up to 2.5 Gb, since 1999. What they have in common is
// enough: the newer ones only want their lists of packets in another format.

#define VENDOR_INTEL 0x8086
#define CARD_SIZE 0x20000

// Controls, as offsets into the card's memory
#define REG_CONTROL 0x0000
#define REG_STATUS 0x0008
#define REG_PHY 0x0020
#define REG_INTERRUPT_CAUSE 0x00C0
#define REG_INTERRUPT_OFF 0x00D8
#define REG_RECEIVE_CONTROL 0x0100
#define REG_SEND_CONTROL 0x0400
#define REG_SEND_GAP 0x0410
#define REG_MEMORY_SPLIT 0x1000
#define REG_MEMORY_SIZE 0x1008
#define REG_RECEIVE_MEMORY 0x2404
#define REG_SEND_MEMORY 0x3404
#define REG_RECEIVE_BASE 0x2800
#define REG_SEND_BASE 0x3800
#define REG_MULTICAST 0x5200
#define REG_MAC_LOW 0x5400
#define REG_MAC_HIGH 0x5404
#define REG_HANG_FIX 0x5BBC

// Offsets from REG_RECEIVE_BASE or REG_SEND_BASE
#define RING_ADDRESS_LOW 0x00
#define RING_ADDRESS_HIGH 0x04
#define RING_LENGTH 0x08
#define RING_KIND 0x0C
#define RING_HEAD 0x10
#define RING_TAIL 0x18
#define RING_CONTROL 0x28

#define CONTROL_LINK_RESET (1u << 3)
#define CONTROL_AUTO_SPEED (1u << 5)
#define CONTROL_LINK_UP (1u << 6)
#define CONTROL_INVERT_SIGNAL (1u << 7)
#define CONTROL_FORCE_SPEED (1u << 11)
#define CONTROL_FORCE_DUPLEX (1u << 12)
#define CONTROL_RESET (1u << 26)
#define CONTROL_PHY_RESET (1u << 31)
#define STATUS_LINK_UP (1u << 1)
#define PHY_WRITE (1u << 26)
#define PHY_READY (1u << 28)
#define PHY_ERROR (1u << 30)
#define PHY_RESTART 0x1200 // switch on, and find out the speed with the other side
#define HANG_FIX (1u << 13)

#define RECEIVE_ENABLE (1u << 1)
#define RECEIVE_GROUPS (1u << 4) // all of them, which IPv6 needs
#define RECEIVE_BROADCAST (1u << 15)
#define RECEIVE_REMOVE_CHECKSUM (1u << 26)
#define SEND_ENABLE (1u << 1)
#define SEND_PAD_SHORT (1u << 3)
#define SEND_RETRIES (15u << 4)
#define SEND_COLLISION_DISTANCE (64u << 12)
#define RING_ENABLE (1u << 25) // old cards ignore it

#define DONE 0x01
#define END_OF_PACKET 0x02
#define PACKET_IS_DAMAGED 0x97 // other bits are about checksums that net.c looks at
#define COMMAND_SEND (0x01 | 0x02 | 0x08) // whole packet, add checksum, report when done

// For the new lists
#define KIND_NEW_LIST (1u << 25 | RECEIVE_SIZE / 1024)
#define NEW_PACKET_IS_DAMAGED (1u << 31)
#define NEW_COMMAND_SEND (3u << 20 | 1u << 24 | 1u << 25 | 1u << 27 | 1u << 29) // the same, and that it is new
#define NEW_LENGTH_SHIFT 14

// What is special about a model
#define KEEP_PHY (1 << 0) // the part for the cable must not be reset, or it gets slow
#define MAY_HANG (1 << 1) // unless a bit without a name is set before a reset
#define FIX_MEMORY (1 << 2) // its memory isn't divided well
#define RESET_SIZES (1 << 3) // a reset forgets to do that
#define NEW_LISTS (1 << 5) // the second way to give them packets
#define KEEP_SPEED (1 << 4) // it can't find out the speed like the others

// The numbers are from the drivers of Linux and iPXE.
static const struct {
    const char* name;
    uint8_t flags;
    uint16_t devices[28]; // and zeros
} models[] = {
    { "Intel 80003ES2LAN", 0, { 0x1096, 0x10BA } },
    { "Intel 82540", 0, { 0x100E, 0x1015, 0x1016, 0x1017, 0x101E } },
    { "Intel 82541", 0, { 0x1013, 0x1014, 0x1018, 0x1076, 0x1077, 0x1078, 0x107C } },
    { "Intel 82543", 0, { 0x1004 } },
    { "Intel 82544", 0, { 0x1008, 0x100C, 0x100D } },
    { "Intel 82545", 0, { 0x100F, 0x1026, 0x1027, 0x1028 } },
    { "Intel 82546", 0, { 0x1010, 0x101D, 0x1079, 0x107A, 0x107B, 0x108A, 0x1099, 0x10B5 } },
    { "Intel 82547", 0, { 0x1019, 0x101A, 0x1075 } },
    { "Intel 82562", FIX_MEMORY, { 0x104C, 0x10C4, 0x10C5 } },
    { "Intel 82562", 0, { 0x10C0, 0x10C2, 0x10C3 } },
    { "Intel 82566", FIX_MEMORY, { 0x1049, 0x104A, 0x104B, 0x104D } },
    { "Intel 82566", 0, { 0x10BD, 0x294C } },
    { "Intel 82567", 0, { 0x10BF, 0x10CB, 0x10CC, 0x10CD, 0x10CE, 0x10DE, 0x10DF, 0x10E5, 0x10F5, 0x1525 } },
    { "Intel 82567", FIX_MEMORY, { 0x1501 } },
    { "Intel 82571", 0, { 0x105E, 0x105F, 0x1060, 0x10A4, 0x10BC, 0x10D9, 0x10DA } },
    { "Intel 82572", 0, { 0x107D, 0x107F, 0x10B9 } },
    { "Intel 82573", 0, { 0x108B, 0x108C, 0x109A } },
    { "Intel 82574", 0, { 0x10D3, 0x10F6 } },
    { "Intel 82575", NEW_LISTS, { 0x10A7, 0x10D6 } },
    { "Intel 82576", NEW_LISTS, { 0x10C9, 0x10E6, 0x10E7, 0x10E8, 0x150A, 0x1526 } },
    { "Intel 82577", 0, { 0x10EA, 0x10EB } },
    { "Intel 82578", 0, { 0x10EF, 0x10F0 } },
    { "Intel 82579", KEEP_PHY, { 0x1502 } },
    { "Intel 82579", 0, { 0x1503 } },
    { "Intel 82580", NEW_LISTS, { 0x150E, 0x1516 } },
    { "Intel 82583", 0, { 0x150C } },
    { "Intel DH8900CC", NEW_LISTS, { 0x0438 } },
    { "Intel I210", RESET_SIZES | NEW_LISTS, { 0x1533, 0x157B } },
    { "Intel I211", NEW_LISTS, { 0x1539 } },
    { "Intel I217-LM", KEEP_PHY, { 0x153A } },
    { "Intel I217-V", KEEP_PHY, { 0x153B } },
    { "Intel I218-LM", KEEP_PHY, { 0x155A, 0x15A0, 0x15A2 } },
    { "Intel I218-V", KEEP_PHY, { 0x1559, 0x15A1, 0x15A3 } },
    { "Intel I219-LM", KEEP_PHY | MAY_HANG, { 0x0D4C, 0x0D4E, 0x0D53, 0x0DC5, 0x156F, 0x15B7, 0x15B9, 0x15BB, 0x15BD, 0x15D7,
        0x15DF, 0x15E1, 0x15E3, 0x15F4, 0x15F9, 0x15FB, 0x1A1C, 0x1A1E, 0x550A, 0x550C, 0x550E, 0x5510, 0x57A0, 0x57B3,
        0x57B5, 0x57B7, 0x57B9 } },
    { "Intel I219-V", KEEP_PHY | MAY_HANG, { 0x0D4D, 0x0D4F, 0x0D55, 0x0DC6, 0x1570, 0x15B8, 0x15BC, 0x15BE, 0x15D6, 0x15D8,
        0x15E0, 0x15E2, 0x15F5, 0x15FA, 0x15FC, 0x1A1D, 0x1A1F, 0x550B, 0x550D, 0x550F, 0x5511, 0x57A1, 0x57B4, 0x57B6,
        0x57B8, 0x57BA } },
    { "Intel I225-IT", RESET_SIZES | NEW_LISTS, { 0x0D9F } },
    { "Intel I225-LM", RESET_SIZES | NEW_LISTS, { 0x15F2 } },
    { "Intel I225-LMvP", RESET_SIZES | NEW_LISTS, { 0x5502 } },
    { "Intel I225-V", RESET_SIZES | NEW_LISTS, { 0x15F3 } },
    { "Intel I226-IT", RESET_SIZES | NEW_LISTS, { 0x125D } },
    { "Intel I226-LM", RESET_SIZES | NEW_LISTS, { 0x125B } },
    { "Intel I226-V", RESET_SIZES | NEW_LISTS, { 0x125C } },
    { "Intel I350", NEW_LISTS, { 0x1521, 0x1524 } },
    { "Intel I354", KEEP_SPEED | NEW_LISTS, { 0x1F41 } },
};

// The card reads and writes these lists by itself. Each entry points to a
// buffer, and the card marks it as done when the buffer is full or sent.
#define NUM_RECEIVE 64 // more than TCP lets the other side send at once
#define NUM_SEND 8

struct ReceiveEntry {
    uint64_t address;
    union {
        struct {
            uint16_t length;
            uint16_t checksum;
            uint8_t status;
            uint8_t errors;
            uint16_t special;
        };
        struct {
            uint32_t new_status; // with errors
            uint16_t new_length;
            uint16_t new_special;
        };
        uint64_t all; // 0 means that the card can use it
    };
};

struct SendEntry {
    uint64_t address;
    union {
        struct {
            uint16_t length;
            uint8_t checksum_offset;
            uint8_t command;
        };
        uint32_t new_command; // with the length
    };
    union {
        uint8_t status; // at the same place for both
        uint32_t new_length;
    };
};

struct Lists {
    volatile struct ReceiveEntry receive[NUM_RECEIVE];
    volatile struct SendEntry send[NUM_SEND] __attribute__((aligned(128)));
    uint8_t receive_buffers[NUM_RECEIVE][RECEIVE_SIZE] __attribute__((aligned(RECEIVE_SIZE)));
    uint8_t send_buffers[NUM_SEND][RECEIVE_SIZE];
};
#define LIST_PAGES ((sizeof(struct Lists) + PAGE_SIZE - 1) / PAGE_SIZE)

struct Intel {
    struct NetworkCard card; // must be first
    uint64_t base;
    bool has_new_lists;
    struct Lists* lists;
    uint32_t next_receive;
    uint32_t next_send;
};

static uint32_t read_reg(const struct Intel* intel, uint32_t reg) {
    return *(volatile uint32_t*) (intel->base + reg);
}

static void write_reg(const struct Intel* intel, uint32_t reg, uint32_t value) {
    *(volatile uint32_t*) (intel->base + reg) = value;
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

// ---- Packets ----

static bool has_link(struct NetworkCard* card) {
    return read_reg((struct Intel*) card, REG_STATUS) & STATUS_LINK_UP;
}

static bool send(struct NetworkCard* card, const uint8_t* data, uint32_t length) {
    struct Intel* intel = (struct Intel*) card;
    volatile struct SendEntry* entry = &intel->lists->send[intel->next_send];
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

    memcpy(intel->lists->send_buffers[intel->next_send], data, length);
    entry->address = (uint64_t) intel->lists->send_buffers[intel->next_send];
    if (intel->has_new_lists) {
        entry->new_command = NEW_COMMAND_SEND | length;
        entry->new_length = length << NEW_LENGTH_SHIFT;
    } else {
        entry->length = length;
        entry->checksum_offset = 0;
        entry->command = COMMAND_SEND;
        entry->new_length = 0;
    }
    barrier();

    intel->next_send = (intel->next_send + 1) % NUM_SEND;
    write_reg(intel, REG_SEND_BASE + RING_TAIL, intel->next_send);
    return true;
}

static uint32_t receive(struct NetworkCard* card, uint8_t data[RECEIVE_SIZE]) {
    struct Intel* intel = (struct Intel*) card;

    while (true) {
        struct ReceiveEntry done;
        volatile struct ReceiveEntry* entry = &intel->lists->receive[intel->next_receive];

        done.all = entry->all;
        uint32_t status = intel->has_new_lists ? done.new_status : done.status;
        uint32_t length = intel->has_new_lists ? done.new_length : done.length;
        bool is_damaged = intel->has_new_lists ? done.new_status & NEW_PACKET_IS_DAMAGED : done.errors & PACKET_IS_DAMAGED;
        if (!(status & DONE)) {
            return 0;
        }

        // skip damaged packets, and big ones split over several buffers
        bool is_good = (status & END_OF_PACKET) && !is_damaged && length <= RECEIVE_SIZE;
        barrier();
        if (is_good) {
            memcpy(data, intel->lists->receive_buffers[intel->next_receive], length);
        }

        // give the buffer back to the card, which may have written over the address
        barrier();
        entry->address = (uint64_t) intel->lists->receive_buffers[intel->next_receive];
        entry->all = 0;
        barrier();
        write_reg(intel, REG_RECEIVE_BASE + RING_TAIL, intel->next_receive);
        intel->next_receive = (intel->next_receive + 1) % NUM_RECEIVE;

        if (is_good && length > 0) {
            return length;
        }
    }
}

// ---- Starting ----

static void set_ring(const struct Intel* intel, uint32_t ring, volatile void* address, uint32_t length) {
    write_reg(intel, ring + RING_ADDRESS_LOW, (uint64_t) address & 0xFFFFFFFF);
    write_reg(intel, ring + RING_ADDRESS_HIGH, (uint64_t) address >> 32);
    write_reg(intel, ring + RING_LENGTH, length);
    write_reg(intel, ring + RING_HEAD, 0);
    write_reg(intel, ring + RING_TAIL, 0);
    if (intel->has_new_lists && ring == REG_RECEIVE_BASE) {
        write_reg(intel, ring + RING_KIND, KIND_NEW_LIST);
    }
    write_reg(intel, ring + RING_CONTROL, read_reg(intel, ring + RING_CONTROL) | RING_ENABLE);

    uint64_t start = timer_ms();
    while (intel->has_new_lists && !(read_reg(intel, ring + RING_CONTROL) & RING_ENABLE) && timer_ms() - start < 10) {
        timer_rest();
    }
}

// Nearly all have the part for the cable at place 1, and a few at 2.
static void restart_phy(const struct Intel* intel) {
    for (uint32_t place = 1; place <= 2; place++) {
        uint64_t start = timer_ms();

        write_reg(intel, REG_PHY, PHY_WRITE | place << 21 | PHY_RESTART);
        while (!(read_reg(intel, REG_PHY) & PHY_READY) && timer_ms() - start < 20) {
            timer_rest();
        }
        if ((read_reg(intel, REG_PHY) & (PHY_READY | PHY_ERROR)) == PHY_READY) {
            return;
        }
    }
}

static bool reset(const struct Intel* intel, uint8_t flags) {
    write_reg(intel, REG_INTERRUPT_OFF, 0xFFFFFFFF);
    write_reg(intel, REG_RECEIVE_CONTROL, 0);
    write_reg(intel, REG_SEND_CONTROL, 0);
    if (flags & MAY_HANG) {
        write_reg(intel, REG_HANG_FIX, read_reg(intel, REG_HANG_FIX) | HANG_FIX);
    }
    if (flags & FIX_MEMORY) {
        write_reg(intel, REG_MEMORY_SPLIT, 0x08);
        write_reg(intel, REG_MEMORY_SIZE, 0x10);
    }
    if (flags & RESET_SIZES) {
        write_reg(intel, REG_RECEIVE_MEMORY, 0x000000A2);
        write_reg(intel, REG_SEND_MEMORY, 0x04000014);
    }
    write_reg(intel, REG_CONTROL, read_reg(intel, REG_CONTROL) | CONTROL_RESET);
    wait_ms(20);
    if (read_reg(intel, REG_CONTROL) & CONTROL_RESET) {
        return false; // it never came back
    }

    // we look for packets ourselves instead of using interrupts
    write_reg(intel, REG_INTERRUPT_OFF, 0xFFFFFFFF);
    read_reg(intel, REG_INTERRUPT_CAUSE);

    uint32_t control = read_reg(intel, REG_CONTROL);
    control &= ~(CONTROL_LINK_RESET | CONTROL_INVERT_SIGNAL | CONTROL_FORCE_SPEED | CONTROL_FORCE_DUPLEX | CONTROL_PHY_RESET);
    control |= CONTROL_LINK_UP | (flags & KEEP_SPEED ? 0 : CONTROL_AUTO_SPEED);
    write_reg(intel, REG_CONTROL, control);
    wait_ms(20);
    if (!(flags & KEEP_PHY) && !(read_reg(intel, REG_STATUS) & STATUS_LINK_UP)) {
        // another system may have switched it off
        write_reg(intel, REG_CONTROL, control | CONTROL_RESET | CONTROL_PHY_RESET);
        wait_ms(20);
        write_reg(intel, REG_CONTROL, control);
        wait_ms(20);
        write_reg(intel, REG_INTERRUPT_OFF, 0xFFFFFFFF);
        restart_phy(intel);
    }
    return true;
}

static bool start_card(struct Intel* intel, uint8_t flags) {
    if (!reset(intel, flags)) {
        return false;
    }

    // the card loads its own address after a reset
    uint32_t low = read_reg(intel, REG_MAC_LOW);
    uint32_t high = read_reg(intel, REG_MAC_HIGH);
    if ((low == 0 && (high & 0xFFFF) == 0) || low == 0xFFFFFFFF) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        intel->card.mac[i] = low >> (8 * i);
    }
    intel->card.mac[4] = high;
    intel->card.mac[5] = high >> 8;
    write_reg(intel, REG_MAC_HIGH, high | 1u << 31); // accept packets for this address

    for (uint32_t i = 0; i < 128; i++) {
        write_reg(intel, REG_MULTICAST + i * 4, 0);
    }

    struct Lists* lists = pages_alloc_low(LIST_PAGES);
    if (lists == NULL) {
        return false;
    }
    memset(lists, 0, sizeof(*lists));
    for (uint32_t i = 0; i < NUM_RECEIVE; i++) {
        lists->receive[i].address = (uint64_t) lists->receive_buffers[i];
    }
    for (uint32_t i = 0; i < NUM_SEND; i++) {
        lists->send[i].address = (uint64_t) lists->send_buffers[i];
        lists->send[i].status = DONE;
    }
    intel->lists = lists;
    barrier();

    set_ring(intel, REG_RECEIVE_BASE, lists->receive, sizeof(lists->receive));
    write_reg(intel, REG_RECEIVE_CONTROL, RECEIVE_ENABLE | RECEIVE_GROUPS | RECEIVE_BROADCAST | RECEIVE_REMOVE_CHECKSUM);
    write_reg(intel, REG_RECEIVE_BASE + RING_TAIL, NUM_RECEIVE - 1);

    set_ring(intel, REG_SEND_BASE, lists->send, sizeof(lists->send));
    write_reg(intel, REG_SEND_GAP, 10 | 8 << 10 | 6 << 20); // the values Intel recommends
    write_reg(intel, REG_SEND_CONTROL, SEND_ENABLE | SEND_PAD_SHORT | SEND_RETRIES | SEND_COLLISION_DISTANCE);

    return true;
}

static int find_model(const struct PciDevice* device) {
    for (size_t i = 0; device->vendor == VENDOR_INTEL && i < sizeof(models) / sizeof(models[0]); i++) {
        for (size_t j = 0; j < sizeof(models[i].devices) / sizeof(models[i].devices[0]) && models[i].devices[j] != 0; j++) {
            if (models[i].devices[j] == device->device) {
                return i;
            }
        }
    }
    return -1;
}

struct NetworkCard* intel_start(const struct PciDevice* device) {
    int model = find_model(device);
    uint64_t base = model >= 0 ? pci_memory_address(device, 0) : 0;

    if (base == 0 || !paging_add_device(base, CARD_SIZE)) {
        return NULL;
    }
    struct Intel* intel = memory_alloc(sizeof(*intel));
    if (intel == NULL) {
        return NULL;
    }

    pci_enable(device);
    intel->base = base;
    intel->has_new_lists = models[model].flags & NEW_LISTS;
    intel->card = (struct NetworkCard) { .name = models[model].name, .has_link = has_link, .send = send, .receive = receive };
    if (!start_card(intel, models[model].flags)) {
        memory_free(intel);
        return NULL;
    }
    return &intel->card;
}
