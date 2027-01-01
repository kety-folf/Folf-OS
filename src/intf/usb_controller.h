#pragma once

#include "usb.h"

// The controllers for USB that are in the computer, of any kind: xhci.c is for PCs since about
// 2012, and ehci.c for the ones before.

// Start all controllers. Returns how many there are.
int controller_start();
struct UsbController* controller_get(int number);

// ---- The ports of the computer, from 1 ----

int controller_num_ports(const struct UsbController* controller);
struct UsbPort* controller_port(struct UsbController* controller, int port);
bool controller_is_connected(struct UsbController* controller, int port);
bool controller_take_change(struct UsbController* controller, int port); // was something plugged in or pulled out?
bool controller_reset_port(struct UsbController* controller, int port, bool is_retry, enum UsbSpeed* speed);

// ---- Devices ----

// Give it an address. Everything about where it is must be filled in. False if that
// didn't work; then nothing is left of it.
bool controller_add(struct UsbDevice* device);
void controller_remove(struct UsbDevice* device);

bool controller_set_control_size(struct UsbDevice* device, uint16_t packet_size);
bool controller_set_hub(struct UsbDevice* device, uint8_t num_ports, uint8_t think_time);
struct UsbPipe* controller_open(struct UsbDevice* device, const struct UsbEndpoint* endpoint); // or NULL

// ---- Transfers ----

#define USB_FAILED (-1)
#define USB_STALLED (-2) // the device doesn't want this

struct UsbRequest {
    uint8_t type;
    uint8_t request;
    uint16_t value;
    uint16_t index;
    uint16_t length;
} __attribute__((packed));

// Ask the device something. The data is in device->buffer. Returns its length, or what
// went wrong.
int controller_control(struct UsbDevice* device, struct UsbRequest request);

// Move data and wait for it. It must not cross a multiple of 64 KB.
int controller_transfer(struct UsbPipe* pipe, void* data, uint32_t length, uint32_t most_ms);

// Make a pipe usable again after a problem. The device may need to know too.
bool controller_clean(struct UsbPipe* pipe);

// For devices that say something when they want to: begin to listen, and look for a result.
// Call these only between controller_try_lock and controller_unlock, for example in an interrupt.
void controller_listen(struct UsbPipe* pipe, void* data, uint32_t length);
bool controller_is_heard(const struct UsbPipe* pipe);
int controller_heard(const struct UsbPipe* pipe, uint32_t length); // the number of bytes, or a problem

// Look at what the controllers have done.
void controller_poll();

// Interrupts must be off.
bool controller_try_lock();
void controller_lock();
void controller_unlock();
