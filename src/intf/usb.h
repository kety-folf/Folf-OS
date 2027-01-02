#pragma once

#include <stdbool.h>
#include <stdint.h>

// Finds what is plugged in, and starts the right driver: usb_input.c for keyboards and
// mice, usb_disk.c for flash drives, usb_network.c for network cards. Hubs are in usb.c itself.

enum UsbSpeed { // the numbers are those of xhci.c
    USB_FULL_SPEED = 1,
    USB_LOW_SPEED = 2,
    USB_HIGH_SPEED = 3,
    USB_SUPER_SPEED = 4, // or more
};

#define USB_PIPES 8 // that one device can use
#define USB_HUB_PORTS 15
#define USB_MOST_DEPTH 5 // hubs behind each other

// Each device has a page for its data. The first half is for usb_control, and drivers
// can use the rest.
#define USB_CONTROL_SIZE 2048
#define USB_DRIVER_BUFFER 2048
#define USB_PIPE_BUFFER 64 // for each pipe, from there on

struct UsbController; // see usb_controller.h

// One direction of data to or from a device
struct UsbPipe {
    struct UsbDevice* device;
    uint8_t number; // 1 is for control. 0 if it isn't used.
    uint8_t address; // as the device calls it
    uint16_t packet_size;

    // our list of what to do
    volatile uint32_t* ring;
    uint32_t next;
    uint32_t round; // only xhci.c
    uint32_t first; // only ehci.c, as the other two
    uint8_t type;
    uint8_t phase;

    // the last transfer
    uint64_t last; // its last part. Only xhci.c
    volatile bool is_waiting;
    volatile int problem; // or 0
    volatile uint32_t left; // bytes that were not used
};

struct UsbPort {
    struct UsbDevice* device; // or NULL
    bool is_useless; // it didn't work, so wait until it is pulled out
};

struct UsbDevice {
    struct UsbController* controller;
    struct UsbDevice* hub; // where it is plugged in, or NULL for the computer itself
    uint8_t port; // from 1
    uint8_t root_port; // the one of the computer, before all hubs
    uint8_t depth; // how many hubs are before it
    uint32_t route; // the ports of those hubs
    enum UsbSpeed speed;
    uint8_t translator; // the slot of the hub that talks to slow devices, or 0
    uint8_t translator_port;

    uint8_t slot; // how the controller calls it
    void* given; // for xhci.c, 1 page each
    void* used;
    uint8_t* buffer;
    struct UsbPipe pipes[USB_PIPES];

    char name[41]; // empty if it doesn't say one
    uint8_t kinds; // USB_KEYBOARD and so on, for what has a driver

    uint8_t num_ports; // if it is a hub
    struct UsbPort ports[USB_HUB_PORTS];
};

// A part of a device: some are both a keyboard and a mouse.
struct UsbInterface {
    uint8_t number;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t protocol;
    uint8_t setting; // some have several, for example one for when they aren't used
    const uint8_t* details; // the descriptors that belong to it
    uint32_t size;
    const uint8_t* all; // those of all parts
    uint32_t all_size;
};

struct UsbEndpoint {
    uint8_t address;
    uint8_t type; // USB_BULK or USB_INTERRUPT
    uint16_t packet_size;
    uint8_t interval;
    uint8_t burst;
};
#define USB_BULK 2
#define USB_INTERRUPT 3
#define USB_IN 0x80

// What a device can be. Some are several.
#define USB_KEYBOARD (1 << 0)
#define USB_MOUSE (1 << 1)
#define USB_DRIVE (1 << 2)
#define USB_HUB (1 << 3)
#define USB_NETWORK (1 << 4)

// Find a way to send or receive. False if there is none.
bool usb_find_endpoint(const struct UsbInterface* interface, uint8_t type, bool is_in, struct UsbEndpoint* endpoint);

// Find another part of the same device that can send and receive data. False if there is none.
bool usb_find_data_interface(const struct UsbInterface* interface, uint8_t number, struct UsbInterface* data);

// Find everything that is there now, and look for changes from then on. Call after
// drives_init().
void usb_start();

// Go through everything that is plugged in. Start with *position = 0; NULL at the end.
const struct UsbDevice* usb_next(int* position);

// Called for every tick of the timer of the first processor.
void usb_tick();

// Wait, and let others run if possible.
void usb_wait(uint32_t ms);

// From now on, others use what the current device offers, so they can't run in the middle
// of a command. Until the driver is done starting.
void usb_keep_others_waiting();
