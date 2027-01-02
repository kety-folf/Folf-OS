#pragma once

#include <stdbool.h>
#include <stdint.h>

struct PciDevice {
    uint8_t bus;
    uint8_t slot;
    uint8_t function;
    uint16_t vendor;
    uint16_t device;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t interface; // how it is controlled
};

// Go through every device. Start with *position = 0; false at the end.
bool pci_next(uint32_t* position, struct PciDevice* device);

// Read or change a device's settings. The offset must be a multiple of 4.
uint32_t pci_read(const struct PciDevice* device, uint8_t offset);
void pci_write(const struct PciDevice* device, uint8_t offset, uint32_t value);

// Get the memory address of a device's controls, or 0 if it has none. A device can have
// up to 6 of them, and most only use number 0. Call paging_add_device before using it.
uint64_t pci_memory_address(const struct PciDevice* device, int number);

// Switch the device on, and let it use memory by itself.
void pci_enable(const struct PciDevice* device);

const char* pci_class_name(const struct PciDevice* device);
