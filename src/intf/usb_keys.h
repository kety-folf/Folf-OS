#pragma once

#include <stdbool.h>
#include <stdint.h>

// USB keyboards say which keys are down, and not what changed. They also don't repeat a
// key, so that is done here.

#define USB_KEYS_SIZE 8 // of what they send

struct UsbKeys {
    uint8_t down[USB_KEYS_SIZE];
    uint8_t repeated; // the key that was pressed last, or 0
    uint64_t repeat_time;
};

// Both call keyboard_handle_key for what changed.
void usb_keys_handle(struct UsbKeys* keys, const uint8_t* data, uint32_t length, uint64_t now);
void usb_keys_repeat(struct UsbKeys* keys, uint64_t now);
