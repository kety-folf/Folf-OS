#pragma once

#include "pci.h"
#include "usb_controller.h"

// What usb_controller.c needs from the driver of each kind of controller. Others use
// usb_controller.h.

#define USB_MAX_PORTS 64

struct UsbControllerKind {
    uint8_t interface; // how PCI calls it
    uint32_t memory_size; // of its registers

    // Start one, or return NULL. Its registers are at this address.
    struct UsbController* (*start)(const struct PciDevice* device, uint64_t address);
    bool (*is_alive)(struct UsbController* controller);
    void (*poll)(struct UsbController* controller); // only while locked

    bool (*is_connected)(struct UsbController* controller, int port);
    bool (*take_change)(struct UsbController* controller, int port);
    bool (*reset_port)(struct UsbController* controller, int port, bool is_retry, enum UsbSpeed* speed);

    bool (*add)(struct UsbDevice* device);
    void (*remove)(struct UsbDevice* device);
    bool (*set_control_size)(struct UsbDevice* device, uint16_t packet_size);
    bool (*set_hub)(struct UsbDevice* device, uint8_t num_ports, uint8_t think_time);
    bool (*open)(struct UsbPipe* pipe, const struct UsbEndpoint* endpoint);
    bool (*clean)(struct UsbPipe* pipe);

    // Begin with something. Later, usb_pipe_done says how it went. Only while locked.
    void (*ask)(struct UsbDevice* device, struct UsbRequest request);
    void (*move)(struct UsbPipe* pipe, void* data, uint32_t length);
};

// Each kind has more behind this.
struct UsbController {
    const struct UsbControllerKind* kind;
    bool is_broken;
    int num_ports;
    struct UsbPort ports[USB_MAX_PORTS + 1];
};

extern const struct UsbControllerKind xhci_kind; // USB 3
extern const struct UsbControllerKind ehci_kind; // USB 2

// problem: 0, USB_FAILED or USB_STALLED
void usb_pipe_done(struct UsbPipe* pipe, int problem);

// Keep the interrupts and the other processors out. Give the result back to unlock.
bool usb_lock();
void usb_unlock(bool were_enabled);

// Wait for a register. False if it takes too long.
bool usb_wait_until(volatile uint32_t* place, uint32_t bits, bool are_set);

// A cleared page for a controller, or NULL
void* usb_get_page(bool can_use_64_bits);
void usb_free_page(volatile void* page);
