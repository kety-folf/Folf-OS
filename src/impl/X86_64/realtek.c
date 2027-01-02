#include "memory.h"
#include "network_drivers.h"
#include "pages.h"
#include "paging.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// Realtek cards for cables, from the 8139 with 100 Mb to the 8125 and its followers. All but
// the oldest take packets in the same way, and differ in how they want to be started.

#define VENDOR_REALTEK 0x10EC
#define CARD_SIZE 0x10000 // the newest use this much, others less

// Controls, as offsets into the card's memory
#define REG_MAC 0x00
#define REG_MULTICAST 0x08
#define REG_SEND_RING 0x20
#define REG_COMMAND 0x37
#define REG_INTERRUPT_MASK 0x3C
#define REG_INTERRUPT_STATUS 0x3E
#define REG_SEND_CONFIG 0x40
#define REG_RECEIVE_CONFIG 0x44
#define REG_LOCK 0x50
#define REG_CONFIG_1 0x52
#define REG_MEDIA_STATUS 0x58 // only 100 Mb
#define REG_PHY 0x60
#define REG_PHY_STATUS 0x6C
#define REG_MAC_INSIDE 0xB0
#define REG_PHY_INSIDE 0xB8
#define REG_STATE 0xD3
#define REG_RECEIVE_MOST 0xDA
#define REG_MODE 0xE0
#define REG_RECEIVE_RING 0xE4
#define REG_SEND_MOST 0xEC
#define REG_MISC 0xF0

// Where packets to send are announced
#define REG_POLL 0x38
#define REG_POLL_100 0xD9
#define REG_POLL_NEW 0x90
#define POLL_NORMAL 0x40

// The newest have these in other places
#define REG_NEW_INTERRUPT_MASK 0x38
#define REG_NEW_INTERRUPT_STATUS 0x3C
#define REG_NEW_MAC 0x19E0

// The oldest have one big receive buffer, and a place for each of 4 packets to send.
#define REG_OLD_SEND_STATUS 0x10
#define REG_OLD_SEND_ADDRESS 0x20
#define REG_OLD_RECEIVE_BUFFER 0x30
#define REG_OLD_RECEIVE_PLACE 0x38

#define COMMAND_RESET 0x10
#define COMMAND_RECEIVE 0x08
#define COMMAND_SEND 0x04
#define COMMAND_IS_EMPTY 0x01
#define UNLOCKED 0xC0
#define MEDIA_NO_LINK 0x04
#define PHY_LINK_UP 0x02
#define STATE_IS_ASLEEP 0x80
#define STATE_IS_READY 0x02
#define MISC_RECEIVE_CLOSED (1u << 19)
#define MODE_RECEIVE 0x02
#define MODE_SEND 0x01
#define MODE_MULTIPLE 0x08
#define MODE_CHECKSUM 0x20
#define MODE_VLAN 0x40

#define RECEIVE_OWN 0x02
#define RECEIVE_GROUPS 0x04 // those in REG_MULTICAST, which IPv6 needs
#define RECEIVE_BROADCAST 0x08
#define RECEIVE_NO_LIMIT (7u << 8) // in how much it copies at once
#define RECEIVE_WHOLE (7u << 13) // don't start before a packet is complete
#define SEND_CONFIG (3u << 24 | 7u << 8)
#define SEND_AUTO_START (1u << 7)

#define PHY_BUSY (1u << 31)
#define PHY_CONTROL 0
#define PHY_ADVERTISE_GIGABIT 9
#define PHY_PAGE 31
#define PHY_RESTART 0x1200 // find out the speed with the other side again

#define ENTRY_OWNED 0x8000 // by the card
#define ENTRY_LAST_OF_RING 0x4000
#define ENTRY_FIRST 0x2000
#define ENTRY_LAST 0x1000
#define ENTRY_ERROR 0x0020
#define ENTRY_LENGTH 0x3FFF
#define CHECKSUM_SIZE 4
#define SHORTEST_FRAME 60

// The version is a part of REG_SEND_CONFIG.
#define VERSION_AUTO_START 0x2C8
#define VERSION_WITH_INSIDE 0x4C0

enum Kind {
    KIND_OLDEST, // 8139
    KIND_100, // 8139C+
    KIND_PCI, // 8169
    KIND_EXPRESS, // 8168
    KIND_NEW, // 8125
};

// The numbers are from the drivers of Linux and iPXE.
static const struct {
    uint16_t vendor;
    uint16_t device;
    enum Kind kind;
    const char* name;
} models[] = {
    { VENDOR_REALTEK, 0x8139, KIND_OLDEST, "Realtek RTL8139" },
    { VENDOR_REALTEK, 0x8138, KIND_OLDEST, "Realtek RTL8139" },
    { 0x1113, 0x1211, KIND_OLDEST, "Accton RTL8139" },
    { 0x1186, 0x1300, KIND_OLDEST, "D-Link DFE-538TX" },
    { 0x1186, 0x1340, KIND_OLDEST, "D-Link DFE-690TXD" },
    { 0x018A, 0x0106, KIND_OLDEST, "LevelOne RTL8139" },
    { 0x1259, 0xA117, KIND_OLDEST, "Allied Telesyn RTL8139" },
    { 0x14EA, 0xAB06, KIND_OLDEST, "Planex FNW-3603-TX" },
    { VENDOR_REALTEK, 0x8167, KIND_PCI, "Realtek RTL8169" },
    { VENDOR_REALTEK, 0x8169, KIND_PCI, "Realtek RTL8169" },
    { 0x1186, 0x4300, KIND_PCI, "D-Link DGE-528T" },
    { 0x1186, 0x4302, KIND_PCI, "D-Link DGE-530T" },
    { 0x1259, 0xC107, KIND_PCI, "Allied Telesyn RTL8169" },
    { 0x1737, 0x1032, KIND_PCI, "Linksys EG1032" },
    { 0x16EC, 0x0116, KIND_PCI, "US Robotics RTL8169" },
    { VENDOR_REALTEK, 0x8129, KIND_PCI, "Realtek RTL8169" },
    { VENDOR_REALTEK, 0x8136, KIND_EXPRESS, "Realtek RTL8101" },
    { VENDOR_REALTEK, 0x8161, KIND_EXPRESS, "Realtek RTL8168" },
    { VENDOR_REALTEK, 0x8162, KIND_EXPRESS, "Realtek RTL8168" },
    { VENDOR_REALTEK, 0x8168, KIND_EXPRESS, "Realtek RTL8168" },
    { VENDOR_REALTEK, 0x2502, KIND_EXPRESS, "Realtek RTL8168" },
    { VENDOR_REALTEK, 0x2600, KIND_EXPRESS, "Realtek RTL8168" },
    { VENDOR_REALTEK, 0x8125, KIND_NEW, "Realtek RTL8125" },
    { VENDOR_REALTEK, 0x3000, KIND_NEW, "Realtek RTL8125" },
    { VENDOR_REALTEK, 0x8126, KIND_NEW, "Realtek RTL8126" },
    { VENDOR_REALTEK, 0x5000, KIND_NEW, "Realtek RTL8126" },
    { VENDOR_REALTEK, 0x8127, KIND_NEW, "Realtek RTL8127" },
};

#define NUM_RECEIVE 64
#define NUM_SEND 8
#define OLD_BUFFER_SIZE 0x8000
#define OLD_BUFFER_CONFIG (2u << 11 | 1u << 7) // that size, and never split a packet
#define OLD_NUM_SEND 4
#define OLD_SEND_DONE (1u << 13)
#define OLD_HEADER_SIZE 4
#define OLD_RECEIVE_FINE 0x0001
#define OLD_NOT_FINISHED 0xFFF0 // instead of a length

struct Entry {
    uint16_t length;
    uint16_t flags;
    uint32_t vlan;
    uint64_t address;
} __attribute__((packed));

struct Lists {
    volatile struct Entry receive[NUM_RECEIVE] __attribute__((aligned(256)));
    volatile struct Entry send[NUM_SEND] __attribute__((aligned(256)));
    uint8_t send_buffers[NUM_SEND][RECEIVE_SIZE] __attribute__((aligned(RECEIVE_SIZE)));
    union {
        uint8_t receive_buffers[NUM_RECEIVE][RECEIVE_SIZE];
        uint8_t old_buffer[OLD_BUFFER_SIZE + RECEIVE_SIZE];
    };
};
#define LIST_PAGES ((sizeof(struct Lists) + PAGE_SIZE - 1) / PAGE_SIZE)

struct Realtek {
    struct NetworkCard card; // must be first
    uint64_t base;
    enum Kind kind;
    uint32_t version;
    struct Lists* lists;
    uint32_t next_receive; // or a place in the big buffer
    uint32_t next_send;
};

static uint8_t read_8(const struct Realtek* realtek, uint32_t reg) {
    return *(volatile uint8_t*) (realtek->base + reg);
}

static uint16_t read_16(const struct Realtek* realtek, uint32_t reg) {
    return *(volatile uint16_t*) (realtek->base + reg);
}

static uint32_t read_32(const struct Realtek* realtek, uint32_t reg) {
    return *(volatile uint32_t*) (realtek->base + reg);
}

static void write_8(const struct Realtek* realtek, uint32_t reg, uint8_t value) {
    *(volatile uint8_t*) (realtek->base + reg) = value;
}

static void write_16(const struct Realtek* realtek, uint32_t reg, uint16_t value) {
    *(volatile uint16_t*) (realtek->base + reg) = value;
}

static void write_32(const struct Realtek* realtek, uint32_t reg, uint32_t value) {
    *(volatile uint32_t*) (realtek->base + reg) = value;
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

// False if it takes too long.
static bool wait_for_8(const struct Realtek* realtek, uint32_t reg, uint8_t mask, uint8_t value) {
    uint64_t start = timer_ms();

    while ((read_8(realtek, reg) & mask) != value) {
        if (timer_ms() - start > 100) {
            return false;
        }
        timer_rest();
    }
    return true;
}

static void clear_interrupts(const struct Realtek* realtek) {
    if (realtek->kind == KIND_NEW) {
        write_32(realtek, REG_NEW_INTERRUPT_STATUS, 0xFFFFFFFF);
    } else {
        write_16(realtek, REG_INTERRUPT_STATUS, 0xFFFF);
    }
}

// ---- Packets ----

static bool has_link(struct NetworkCard* card) {
    const struct Realtek* realtek = (struct Realtek*) card;

    if (realtek->kind == KIND_OLDEST || realtek->kind == KIND_100) {
        return !(read_8(realtek, REG_MEDIA_STATUS) & MEDIA_NO_LINK);
    }
    return read_8(realtek, REG_PHY_STATUS) & PHY_LINK_UP;
}

static bool is_sent(const struct Realtek* realtek, uint32_t number) {
    if (realtek->kind == KIND_OLDEST) {
        return read_32(realtek, REG_OLD_SEND_STATUS + number * 4) & OLD_SEND_DONE;
    }
    return !(realtek->lists->send[number].flags & ENTRY_OWNED);
}

// Hand over the packet in the buffer with this number.
static void start_sending(const struct Realtek* realtek, uint32_t number, uint32_t length) {
    volatile struct Entry* entry = &realtek->lists->send[number];

    if (realtek->kind == KIND_OLDEST) {
        write_32(realtek, REG_OLD_SEND_STATUS + number * 4, length);
        return;
    }
    entry->length = length;
    entry->vlan = 0;
    barrier();
    entry->flags = ENTRY_OWNED | ENTRY_FIRST | ENTRY_LAST | (number == NUM_SEND - 1 ? ENTRY_LAST_OF_RING : 0);
    barrier();
    if (realtek->kind == KIND_NEW) {
        write_16(realtek, REG_POLL_NEW, 1);
    } else {
        write_8(realtek, realtek->kind == KIND_100 ? REG_POLL_100 : REG_POLL, POLL_NORMAL);
    }
}

static bool send(struct NetworkCard* card, const uint8_t* data, uint32_t length) {
    struct Realtek* realtek = (struct Realtek*) card;
    uint32_t number = realtek->next_send;
    uint8_t* buffer = realtek->lists->send_buffers[number];
    uint64_t start = timer_ms();

    if (length == 0 || length > FRAME_SIZE) {
        return false;
    }

    // wait for an old packet to leave if the list is full
    while (!is_sent(realtek, number)) {
        if (timer_ms() - start > 100) {
            return false;
        }
        timer_rest();
    }

    memcpy(buffer, data, length);
    if (length < SHORTEST_FRAME) {
        memset(buffer + length, 0, SHORTEST_FRAME - length);
        length = SHORTEST_FRAME;
    }
    barrier();
    start_sending(realtek, number, length);
    realtek->next_send = (number + 1) % (realtek->kind == KIND_OLDEST ? OLD_NUM_SEND : NUM_SEND);
    return true;
}

static void give_entry(const struct Realtek* realtek, uint32_t number) {
    volatile struct Entry* entry = &realtek->lists->receive[number];

    entry->length = RECEIVE_SIZE;
    entry->vlan = 0;
    entry->address = (uint64_t) realtek->lists->receive_buffers[number];
    barrier();
    entry->flags = ENTRY_OWNED | (number == NUM_RECEIVE - 1 ? ENTRY_LAST_OF_RING : 0);
}

static uint32_t receive(struct NetworkCard* card, uint8_t data[RECEIVE_SIZE]) {
    struct Realtek* realtek = (struct Realtek*) card;

    while (!(realtek->lists->receive[realtek->next_receive].flags & ENTRY_OWNED)) {
        uint32_t number = realtek->next_receive;
        uint32_t length = realtek->lists->receive[number].length & ENTRY_LENGTH;
        uint16_t flags = realtek->lists->receive[number].flags;

        // skip damaged packets, and big ones split over several buffers
        bool is_good = (flags & ENTRY_FIRST) && (flags & ENTRY_LAST) && !(flags & ENTRY_ERROR)
            && length > CHECKSUM_SIZE && length <= RECEIVE_SIZE;
        barrier();
        if (is_good) {
            memcpy(data, realtek->lists->receive_buffers[number], length - CHECKSUM_SIZE);
        }

        barrier();
        give_entry(realtek, number);
        realtek->next_receive = (number + 1) % NUM_RECEIVE;
        clear_interrupts(realtek); // some stop after their list was full once, until this
        if (is_good) {
            return length - CHECKSUM_SIZE;
        }
    }

    return 0;
}

static void start_old_receiving(struct Realtek* realtek) {
    write_8(realtek, REG_COMMAND, COMMAND_SEND);
    write_32(realtek, REG_OLD_RECEIVE_BUFFER, (uint64_t) realtek->lists->old_buffer);
    write_8(realtek, REG_COMMAND, COMMAND_SEND | COMMAND_RECEIVE);
    write_32(realtek, REG_RECEIVE_CONFIG, RECEIVE_WHOLE | RECEIVE_NO_LIMIT | OLD_BUFFER_CONFIG | RECEIVE_BROADCAST | RECEIVE_GROUPS | RECEIVE_OWN);
    write_16(realtek, REG_OLD_RECEIVE_PLACE, (uint16_t) -16);
    clear_interrupts(realtek);
    realtek->next_receive = 0;
}

static uint32_t receive_old(struct NetworkCard* card, uint8_t data[RECEIVE_SIZE]) {
    struct Realtek* realtek = (struct Realtek*) card;

    if (read_8(realtek, REG_COMMAND) & COMMAND_IS_EMPTY) {
        return 0;
    }
    const uint8_t* packet = realtek->lists->old_buffer + realtek->next_receive;
    barrier();
    uint32_t status = packet[0] | packet[1] << 8;
    uint32_t length = packet[2] | packet[3] << 8;

    if (length == OLD_NOT_FINISHED) {
        return 0;
    }
    if (!(status & OLD_RECEIVE_FINE) || length <= CHECKSUM_SIZE || length > FRAME_SIZE + CHECKSUM_SIZE) {
        start_old_receiving(realtek); // nobody knows where the next one is
        return 0;
    }
    memcpy(data, packet + OLD_HEADER_SIZE, length - CHECKSUM_SIZE);
    barrier();
    realtek->next_receive = (realtek->next_receive + OLD_HEADER_SIZE + length + 3) / 4 * 4 % OLD_BUFFER_SIZE;
    write_16(realtek, REG_OLD_RECEIVE_PLACE, realtek->next_receive - 16);
    clear_interrupts(realtek);
    return length - CHECKSUM_SIZE;
}

// ---- The part for the cable ----

static bool wait_for_phy(const struct Realtek* realtek, uint32_t reg, bool is_busy) {
    uint64_t start = timer_ms();

    while (((read_32(realtek, reg) & PHY_BUSY) != 0) != is_busy) {
        if (timer_ms() - start > 20) {
            return false;
        }
    }
    return true;
}

static void write_phy(const struct Realtek* realtek, uint32_t number, uint16_t value) {
    if (realtek->version >= VERSION_WITH_INSIDE) {
        write_32(realtek, REG_PHY_INSIDE, PHY_BUSY | (0xA400 + number * 2) << 15 | value);
        wait_for_phy(realtek, REG_PHY_INSIDE, false);
    } else {
        write_32(realtek, REG_PHY, PHY_BUSY | number << 16 | value);
        wait_for_phy(realtek, REG_PHY, false);
    }
}

static uint16_t read_phy(const struct Realtek* realtek, uint32_t number) {
    uint32_t reg = realtek->version >= VERSION_WITH_INSIDE ? REG_PHY_INSIDE : REG_PHY;

    write_32(realtek, reg, reg == REG_PHY_INSIDE ? (0xA400 + number * 2) << 15 : number << 16);
    return wait_for_phy(realtek, reg, true) ? read_32(realtek, reg) : 0;
}

// Another system may have switched it off.
static void wake_phy(const struct Realtek* realtek) {
    if (realtek->version < VERSION_WITH_INSIDE) {
        write_phy(realtek, PHY_PAGE, 0);
    }
    write_phy(realtek, PHY_ADVERTISE_GIGABIT, read_phy(realtek, PHY_ADVERTISE_GIGABIT) | 0x0200);
    write_phy(realtek, PHY_CONTROL, PHY_RESTART);
}

// ---- Starting ----

static void change_inside(const struct Realtek* realtek, uint32_t reg, uint16_t clear, uint16_t set) {
    write_32(realtek, REG_MAC_INSIDE, reg << 15);
    uint16_t value = read_32(realtek, REG_MAC_INSIDE);
    write_32(realtek, REG_MAC_INSIDE, 1u << 31 | reg << 15 | ((value & ~clear) | set));
}

// From here on, packets go through the card, and not to a part that only waits to wake the
// computer up.
static void open_gate(const struct Realtek* realtek) {
    write_8(realtek, REG_STATE, read_8(realtek, REG_STATE) & ~STATE_IS_ASLEEP);
    if (realtek->version >= VERSION_WITH_INSIDE) {
        change_inside(realtek, 0xE8DE, 1 << 14, 0);
        wait_for_8(realtek, REG_STATE, STATE_IS_READY, STATE_IS_READY);
        if (realtek->kind != KIND_NEW) {
            change_inside(realtek, 0xE8DE, 0, 1 << 15);
            wait_for_8(realtek, REG_STATE, STATE_IS_READY, STATE_IS_READY);
        }
    }
}

// Realtek doesn't say what these mean. They are the ones that the driver of Linux uses.
static void prepare_new(const struct Realtek* realtek) {
    static const uint16_t changes[][3] = { // place, bits to clear, bits to set
        { 0xC0AA, 0xFFFF, 0x07D0 }, { 0xC0A6, 0xFFFF, 0x0150 }, { 0xC01E, 0xFFFF, 0x5555 },
        { 0xD40A, 0x0010, 0x0000 }, { 0xC140, 0xFFFF, 0xFFFF }, { 0xC142, 0xFFFF, 0xFFFF },
        { 0xD3E2, 0x0FFF, 0x03A9 }, { 0xD3E4, 0x00FF, 0x0000 }, { 0xE860, 0x0000, 0x0080 },
        { 0xEB58, 0x0001, 0x0000 }, { 0xC0B4, 0x0000, 0x000C }, { 0xEB6A, 0x00FF, 0x0033 },
        { 0xEB50, 0x03E0, 0x0040 }, { 0xE056, 0x00F0, 0x0000 }, { 0xE040, 0x1000, 0x0000 },
        { 0xEA1C, 0x0007, 0x0001 }, { 0xE0C0, 0x4F0F, 0x4403 }, { 0xE052, 0x0080, 0x0068 },
        { 0xD430, 0x0FFF, 0x047F }, { 0xEB54, 0x0000, 0x0001 }, { 0xEB54, 0x0001, 0x0000 },
        { 0xE098, 0xFFFF, 0xC302 },
    };
    uint32_t version = realtek->version & 0x7CF;
    bool is_8125b = version == 0x641;
    bool is_8126 = version == 0x649 || version == 0x64A;
    bool is_8127 = version == 0x6C9;

    write_16(realtek, 0x382, 0x221B);
    write_32(realtek, 0x4500, 0); // one list for all packets
    write_16(realtek, 0x4800, 0);
    write_8(realtek, REG_CONFIG_1, read_8(realtek, REG_CONFIG_1) & ~0x10);
    if (is_8126 || is_8127) {
        write_8(realtek, 0xD8, read_8(realtek, 0xD8) & ~0x02);
        change_inside(realtek, 0xEA1C, 0x0300, 0);
    }
    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {
        change_inside(realtek, changes[i][0], changes[i][1], changes[i][2]);
    }
    change_inside(realtek, 0xE614, is_8127 ? 0x0F00 : 0x0700, is_8127 ? 0x0F00 : is_8126 ? 0x0400 : is_8125b ? 0x0200 : 0x0300);
    change_inside(realtek, 0xE63E, 0x0C30, is_8125b ? 0 : 0x0020);
    write_16(realtek, 0x1880, read_16(realtek, 0x1880) & ~0x0030);
}

static bool reset(const struct Realtek* realtek) {
    if (realtek->kind == KIND_NEW) {
        write_32(realtek, REG_NEW_INTERRUPT_MASK, 0);
    } else {
        write_16(realtek, REG_INTERRUPT_MASK, 0);
    }
    write_32(realtek, REG_RECEIVE_CONFIG, read_32(realtek, REG_RECEIVE_CONFIG) & ~0x3Fu); // accept nothing
    write_8(realtek, REG_COMMAND, COMMAND_RESET);
    if (!wait_for_8(realtek, REG_COMMAND, COMMAND_RESET, 0)) {
        return false;
    }
    clear_interrupts(realtek);
    return true;
}

static bool read_mac(struct Realtek* realtek) {
    for (int place = 0; place < (realtek->kind == KIND_NEW ? 2 : 1); place++) {
        uint8_t all = 0;

        for (int i = 0; i < 6; i++) {
            realtek->card.mac[i] = read_8(realtek, (place == 0 ? REG_MAC : REG_NEW_MAC) + i);
            all |= realtek->card.mac[i];
        }
        if (all != 0 && !(realtek->card.mac[0] & 1)) {
            // it accepts packets for the address that is here
            write_8(realtek, REG_LOCK, UNLOCKED);
            write_32(realtek, REG_MAC + 4, realtek->card.mac[4] | realtek->card.mac[5] << 8);
            read_32(realtek, REG_MAC + 4);
            write_32(realtek, REG_MAC, realtek->card.mac[0] | realtek->card.mac[1] << 8 | realtek->card.mac[2] << 16
                | (uint32_t) realtek->card.mac[3] << 24);
            write_8(realtek, REG_LOCK, 0);
            return true;
        }
    }
    return false;
}

static void set_rings(const struct Realtek* realtek) {
    struct Lists* lists = realtek->lists;

    for (uint32_t i = 0; i < NUM_RECEIVE; i++) {
        give_entry(realtek, i);
    }
    for (uint32_t i = 0; i < NUM_SEND; i++) {
        lists->send[i].address = (uint64_t) lists->send_buffers[i];
        lists->send[i].flags = i == NUM_SEND - 1 ? ENTRY_LAST_OF_RING : 0;
    }
    barrier();
    // some take both halves when the lower one is written
    write_32(realtek, REG_SEND_RING + 4, 0);
    write_32(realtek, REG_SEND_RING, (uint64_t) lists->send);
    write_32(realtek, REG_RECEIVE_RING + 4, 0);
    write_32(realtek, REG_RECEIVE_RING, (uint64_t) lists->receive);
}

static uint32_t receive_config(const struct Realtek* realtek) {
    uint32_t config = RECEIVE_NO_LIMIT | RECEIVE_BROADCAST | RECEIVE_GROUPS | RECEIVE_OWN;

    if (realtek->kind == KIND_NEW) {
        return config | 8u << 27 | ((realtek->version & 0x7CF) != 0x609 ? 1u << 11 : 0);
    }
    return config | (realtek->version >= VERSION_WITH_INSIDE ? 3u << 14 | 1u << 11 : RECEIVE_WHOLE);
}

static void start_rings(const struct Realtek* realtek) {
    bool is_express = realtek->kind == KIND_EXPRESS;

    write_8(realtek, REG_LOCK, UNLOCKED);
    uint16_t mode = read_16(realtek, REG_MODE) & ~(MODE_VLAN | MODE_CHECKSUM);
    if (realtek->kind == KIND_100) {
        mode |= MODE_RECEIVE | MODE_SEND | MODE_MULTIPLE;
    } else if (realtek->kind == KIND_PCI) {
        mode |= MODE_MULTIPLE;
    }
    write_16(realtek, REG_MODE, mode);

    if (realtek->version == VERSION_AUTO_START || realtek->version >= 0x440) {
        open_gate(realtek);
    }
    if (realtek->kind == KIND_NEW) {
        prepare_new(realtek);
    } else if (realtek->kind != KIND_100) {
        write_8(realtek, REG_SEND_MOST, realtek->version >= VERSION_AUTO_START && is_express ? 0x27 : 0x3F);
    }
    if (realtek->version >= VERSION_WITH_INSIDE) {
        write_32(realtek, REG_MISC, read_32(realtek, REG_MISC) & ~MISC_RECEIVE_CLOSED);
    }
    if (realtek->kind != KIND_100) {
        write_16(realtek, REG_RECEIVE_MOST, RECEIVE_SIZE);
    }
    set_rings(realtek);
    write_8(realtek, REG_LOCK, 0);

    write_8(realtek, REG_COMMAND, COMMAND_SEND | COMMAND_RECEIVE);
    write_32(realtek, REG_SEND_CONFIG, SEND_CONFIG | (is_express && realtek->version >= VERSION_AUTO_START ? SEND_AUTO_START : 0));
    write_32(realtek, REG_RECEIVE_CONFIG, receive_config(realtek));
}

static void start_oldest(struct Realtek* realtek) {
    write_8(realtek, REG_LOCK, UNLOCKED);
    write_8(realtek, REG_CONFIG_1, read_8(realtek, REG_CONFIG_1) & ~0x03); // the two that mean sleep
    write_8(realtek, REG_LOCK, 0);
    for (uint32_t i = 0; i < OLD_NUM_SEND; i++) {
        write_32(realtek, REG_OLD_SEND_ADDRESS + i * 4, (uint64_t) realtek->lists->send_buffers[i]);
    }
    start_old_receiving(realtek);
    write_32(realtek, REG_SEND_CONFIG, SEND_CONFIG);
}

static bool start_card(struct Realtek* realtek) {
    bool has_gigabit = realtek->kind != KIND_OLDEST && realtek->kind != KIND_100;

    if (!reset(realtek)) {
        return false;
    }
    // the PCI ones have other versions that would look like newer ones
    realtek->version = realtek->kind >= KIND_EXPRESS ? read_32(realtek, REG_SEND_CONFIG) >> 20 & 0xFCF : 0;
    if (!read_mac(realtek)) {
        return false;
    }
    realtek->lists = pages_alloc_low(LIST_PAGES);
    if (realtek->lists == NULL) {
        return false;
    }
    memset(realtek->lists, 0, sizeof(*realtek->lists));
    write_32(realtek, REG_MULTICAST, UINT32_MAX);
    write_32(realtek, REG_MULTICAST + 4, UINT32_MAX);

    if (realtek->kind == KIND_OLDEST) {
        start_oldest(realtek);
    } else {
        start_rings(realtek);
    }
    wait_ms(1);
    if (has_gigabit && !has_link(&realtek->card)) {
        wake_phy(realtek);
    }
    return true;
}

struct NetworkCard* realtek_start(const struct PciDevice* device) {
    size_t model = 0;
    uint64_t base = 0;

    while (model < sizeof(models) / sizeof(models[0])
        && (models[model].vendor != device->vendor || models[model].device != device->device)) {
        model++;
    }
    if (model == sizeof(models) / sizeof(models[0])) {
        return NULL;
    }
    for (int i = 0; i < 6 && base == 0; i++) {
        base = pci_memory_address(device, i);
    }
    struct Realtek* realtek = base != 0 && paging_add_device(base, CARD_SIZE) ? memory_alloc(sizeof(*realtek)) : NULL;
    if (realtek == NULL) {
        return NULL;
    }

    pci_enable(device);
    memset(realtek, 0, sizeof(*realtek));
    realtek->base = base;
    realtek->kind = models[model].kind;
    if (realtek->kind == KIND_OLDEST && device->vendor == VENDOR_REALTEK && (pci_read(device, 8) & 0xFF) >= 0x20) {
        realtek->kind = KIND_100;
    }
    realtek->card.name = models[model].name;
    realtek->card.has_link = has_link;
    realtek->card.send = send;
    realtek->card.receive = realtek->kind == KIND_OLDEST ? receive_old : receive;
    if (!start_card(realtek)) {
        memory_free(realtek);
        return NULL;
    }
    return &realtek->card;
}
