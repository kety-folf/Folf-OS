#include "usb_keys.h"
#include "keyboard.h"
#include "string.h"

#define FIRST_KEY 2 // the first byte has the keys like Ctrl, and the second nothing
#define TOO_MANY 1 // so many are down that it can't tell which
#define REPEAT_AFTER 400 // ms
#define REPEAT_EVERY 33

#define EXTENDED 0x100 // old keyboards send another number before these

// The numbers of old keyboards, which the rest of Folf-OS knows
static const uint16_t old_numbers[0x66] = {
    [0x04] = 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, // a to m
    0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C, // n to z
    0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, // 1 to 0
    0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, // Enter, Esc, Backspace, Tab, Space - = [ ] and \ twice
    0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3A, // ; ' ` , . / and Caps Lock
    0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58, // F1 to F12
    EXTENDED | 0x37, 0x46, 0, // Print, Scroll Lock, Pause
    EXTENDED | 0x52, EXTENDED | 0x47, EXTENDED | 0x49, EXTENDED | 0x53, EXTENDED | 0x4F, EXTENDED | 0x51, // Insert, Home, Page Up, Delete, End, Page Down
    EXTENDED | 0x4D, EXTENDED | 0x4B, EXTENDED | 0x50, EXTENDED | 0x48, // right, left, down, up
    0x45, EXTENDED | 0x35, 0x37, 0x4A, 0x4E, EXTENDED | 0x1C, // number pad: Num Lock / * - + Enter
    0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49, 0x52, 0x53, // 1 to 9, 0 and the dot
    0x56, EXTENDED | 0x5D, // another \ and the menu
};

// Ctrl, Shift, Alt and the logo on the left, and then on the right
static const uint16_t old_modifiers[8] = { 0x1D, 0x2A, 0x38, EXTENDED | 0x5B, EXTENDED | 0x1D, 0x36, EXTENDED | 0x38, EXTENDED | 0x5C };

static void send(uint16_t number, bool is_pressed) {
    if (number != 0) {
        keyboard_handle_key(number & 0xFF, number & EXTENDED, is_pressed);
    }
}

static void send_key(uint8_t key, bool is_pressed) {
    send(key < sizeof(old_numbers) / sizeof(old_numbers[0]) ? old_numbers[key] : 0, is_pressed);
}

static bool has_key(const uint8_t* data, uint8_t key) {
    for (int i = FIRST_KEY; i < USB_KEYS_SIZE; i++) {
        if (data[i] == key) {
            return true;
        }
    }
    return false;
}

void usb_keys_handle(struct UsbKeys* keys, const uint8_t* data, uint32_t length, uint64_t now) {
    if (length < USB_KEYS_SIZE || data[FIRST_KEY] == TOO_MANY) {
        return;
    }

    for (int i = FIRST_KEY; i < USB_KEYS_SIZE; i++) {
        if (keys->down[i] != 0 && !has_key(data, keys->down[i])) {
            send_key(keys->down[i], false);
            keys->repeated = keys->repeated == keys->down[i] ? 0 : keys->repeated;
        }
    }
    for (int i = 0; i < 8; i++) {
        if ((data[0] ^ keys->down[0]) & 1 << i) {
            send(old_modifiers[i], data[0] & 1 << i);
        }
    }
    for (int i = FIRST_KEY; i < USB_KEYS_SIZE; i++) {
        if (data[i] != 0 && !has_key(keys->down, data[i])) {
            send_key(data[i], true);
            keys->repeated = data[i];
            keys->repeat_time = now + REPEAT_AFTER;
        }
    }
    memcpy(keys->down, data, USB_KEYS_SIZE);
}

void usb_keys_repeat(struct UsbKeys* keys, uint64_t now) {
    if (keys->repeated != 0 && now >= keys->repeat_time) {
        keys->repeat_time = now + REPEAT_EVERY;
        send_key(keys->repeated, true);
    }
}
