#pragma once

#include "usb.h"

// What usb.c starts when it finds such a device. Each returns false if it can't use this one.
// When it is pulled out, usb.c calls remove for every driver.

bool usb_input_start(struct UsbDevice* device, const struct UsbInterface* interface);
void usb_input_remove(struct UsbDevice* device);
void usb_input_tick(); // for every ms, while xHCI is locked
void usb_input_update(); // now and then, when there is time

bool usb_disk_start(struct UsbDevice* device, const struct UsbInterface* interface);
void usb_disk_remove(struct UsbDevice* device);

bool usb_network_knows(const struct UsbInterface* interface); // without starting it
bool usb_network_start(struct UsbDevice* device, const struct UsbInterface* interface);
void usb_network_remove(struct UsbDevice* device);
