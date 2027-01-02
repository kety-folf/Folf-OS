#include "pci.h"
#include "port.h"
#include "timer.h"

#define PCI_ADDRESS 0xCF8
#define PCI_DATA 0xCFC

#define PCI_ID 0x00
#define PCI_COMMAND 0x04
#define PCI_CLASS 0x08
#define PCI_HEADER 0x0C
#define PCI_BAR0 0x10
#define PCI_FEATURES 0x34 // where a list starts
#define NUM_BARS 6

#define COMMAND_MEMORY (1 << 1)
#define COMMAND_BUS_MASTER (1 << 2)
#define STATUS_HAS_FEATURES (1 << 20)

#define FEATURE_POWER 1
#define MOST_FEATURES 48
#define POWER_STATE 3 // 0 is on
#define POWER_CHANGED (1 << 15) // writing 1 clears it

// 256 buses with 32 slots, each with up to 8 functions
#define NUM_POSITIONS (256 * 32 * 8)

static void select(const struct PciDevice* device, uint8_t offset) {
    port_write_long(PCI_ADDRESS, 0x80000000 | (uint32_t) device->bus << 16 | device->slot << 11 | device->function << 8 | (offset & 0xFC));
}

uint32_t pci_read(const struct PciDevice* device, uint8_t offset) {
    select(device, offset);
    return port_read_long(PCI_DATA);
}

void pci_write(const struct PciDevice* device, uint8_t offset, uint32_t value) {
    select(device, offset);
    port_write_long(PCI_DATA, value);
}

bool pci_next(uint32_t* position, struct PciDevice* device) {
    while (*position < NUM_POSITIONS) {
        device->bus = *position >> 8;
        device->slot = (*position >> 3) & 31;
        device->function = *position & 7;

        uint32_t id = pci_read(device, PCI_ID);
        if ((id & 0xFFFF) == 0xFFFF) {
            // nothing here; without function 0 there are no others
            *position += device->function == 0 ? 8 : 1;
            continue;
        }

        bool has_more_functions = device->function > 0 || (pci_read(device, PCI_HEADER) & (1 << 23));
        *position += has_more_functions ? 1 : 8;

        uint32_t class_info = pci_read(device, PCI_CLASS);
        device->vendor = id & 0xFFFF;
        device->device = id >> 16;
        device->class_code = class_info >> 24;
        device->subclass = (class_info >> 16) & 0xFF;
        device->interface = (class_info >> 8) & 0xFF;
        return true;
    }

    return false;
}

uint64_t pci_memory_address(const struct PciDevice* device, int number) {
    uint32_t bar = pci_read(device, PCI_BAR0 + number * 4);

    if (bar & 1) {
        return 0; // uses ports instead of memory
    }

    uint64_t address = bar & 0xFFFFFFF0;
    bool is_64_bit = ((bar >> 1) & 3) == 2;
    if (is_64_bit && number + 1 < NUM_BARS) {
        address |= (uint64_t) pci_read(device, PCI_BAR0 + number * 4 + 4) << 32;
    }
    return address;
}

// The system that ran before may have switched a device off. Then it forgets its addresses.
static void wake(const struct PciDevice* device) {
    uint32_t addresses[NUM_BARS];
    uint8_t place = pci_read(device, PCI_COMMAND) & STATUS_HAS_FEATURES ? pci_read(device, PCI_FEATURES) & 0xFC : 0;

    for (int i = 0; i < MOST_FEATURES && place >= 0x40 && (pci_read(device, place) & 0xFF) != FEATURE_POWER; i++) {
        place = pci_read(device, place) >> 8 & 0xFC;
    }
    if (place < 0x40 || (pci_read(device, place) & 0xFF) != FEATURE_POWER || !(pci_read(device, place + 4) & POWER_STATE)) {
        return;
    }

    for (int i = 0; i < NUM_BARS; i++) {
        addresses[i] = pci_read(device, PCI_BAR0 + i * 4);
    }
    pci_write(device, place + 4, pci_read(device, place + 4) & ~(uint32_t) (POWER_STATE | POWER_CHANGED));
    uint64_t start = timer_ms();
    while (timer_ms() - start <= 10) {
        timer_rest();
    }
    for (int i = 0; i < NUM_BARS; i++) {
        pci_write(device, PCI_BAR0 + i * 4, addresses[i]);
    }
}

void pci_enable(const struct PciDevice* device) {
    wake(device);

    // the top half is the status, where writing 0 changes nothing
    uint32_t command = pci_read(device, PCI_COMMAND) & 0xFFFF;
    pci_write(device, PCI_COMMAND, command | COMMAND_MEMORY | COMMAND_BUS_MASTER);
}

const char* pci_class_name(const struct PciDevice* device) {
    switch (device->class_code) {
        case 0x01: return "Disk controller";
        case 0x02: return "Network card";
        case 0x03: return "Graphics";
        case 0x04: return "Sound or video";
        case 0x05: return "Memory";
        case 0x06: return "Motherboard";
        case 0x07: return "Serial or parallel port";
        case 0x08: return "System device";
        case 0x09: return "Input device";
        case 0x0C: return device->subclass == 0x03 ? "USB controller" : "Bus controller";
        case 0x0D: return "Wireless";
        default: return "Other";
    }
}
