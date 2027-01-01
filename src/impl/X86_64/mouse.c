#include "mouse.h"
#include "interrupts.h"
#include "port.h"
#include "timer.h"

#define DATA 0x60
#define STATUS 0x64
#define COMMAND 0x64

#define STATUS_HAS_DATA (1 << 0)
#define STATUS_IS_BUSY (1 << 1)
#define STATUS_FROM_MOUSE (1 << 5)

// For the controller
#define READ_SETTINGS 0x20
#define WRITE_SETTINGS 0x60
#define CONNECT_MOUSE 0xA8
#define STOP_KEYBOARD 0xAD
#define START_KEYBOARD 0xAE
#define TO_MOUSE 0xD4
#define SETTING_MOUSE_IRQ (1 << 1)
#define SETTING_KEYBOARD_OFF (1 << 4)
#define SETTING_MOUSE_OFF (1 << 5)

// For the mouse
#define MOUSE_NORMAL 0xF6
#define MOUSE_ON 0xF4
#define MOUSE_OFF 0xF5
#define MOUSE_OK 0xFA

#define TRIES 50000 // reading a port takes about 1 microsecond

// What it sends: these, then how far it moved right, then up
#define BUTTON_LEFT (1 << 0)
#define BUTTON_RIGHT (1 << 1)
#define ALWAYS_SET (1 << 3)
#define X_IS_NEGATIVE (1 << 4)
#define Y_IS_NEGATIVE (1 << 5)
#define TOO_FAR (3 << 6)
#define PACKET_SIZE 3
#define PACKET_TIME 50 // ms. Bytes further apart don't belong together.

static volatile bool is_on = false;
static volatile bool is_answering = false;
static uint8_t packet[PACKET_SIZE];
static int packet_length = 0;
static uint64_t last_byte_time = 0;

// Changed by the interrupt handler, maybe on another processor
static int moved_x = 0;
static int moved_y = 0;
static bool is_changed = false;
static bool was_clicked = false;
static bool was_right_clicked = false;
static bool is_right_down = false; // only used by the interrupt handler
static bool is_down = false;

static bool send(uint16_t port, uint8_t value) {
    for (int i = 0; i < TRIES; i++) {
        if (!(port_read(STATUS) & STATUS_IS_BUSY)) {
            port_write(port, value);
            return true;
        }
    }
    return false;
}

// Wait for an answer, and ignore the other device. -1 if none comes.
static int receive(bool from_mouse) {
    for (int i = 0; i < TRIES; i++) {
        uint8_t status = port_read(STATUS);

        if (status & STATUS_HAS_DATA) {
            uint8_t value = port_read(DATA);
            if (!(status & STATUS_FROM_MOUSE) == !from_mouse) {
                return value;
            }
        }
    }
    return -1;
}

static bool tell_mouse(uint8_t command) {
    if (!send(COMMAND, TO_MOUSE) || !send(DATA, command)) {
        return false;
    }

    // it may have been sending a movement
    for (int i = 0; i < 2 * PACKET_SIZE; i++) {
        int answer = receive(true);
        if (answer == MOUSE_OK || answer < 0) {
            return answer == MOUSE_OK;
        }
    }
    return false;
}

static bool change_settings() {
    // forget what was sent before, or it would look like the settings
    for (int i = 0; i < 16 && (port_read(STATUS) & STATUS_HAS_DATA); i++) {
        port_read(DATA);
    }
    if (!send(COMMAND, READ_SETTINGS)) {
        return false;
    }
    int settings = receive(false);
    if (settings < 0) {
        return false;
    }

    settings = (settings | SETTING_MOUSE_IRQ) & ~(SETTING_MOUSE_OFF | SETTING_KEYBOARD_OFF);
    return send(COMMAND, WRITE_SETTINGS) && send(DATA, settings);
}

static bool set_up() {
    // no keys meanwhile, because they arrive in the same place as the settings
    bool is_ready = send(COMMAND, CONNECT_MOUSE) && send(COMMAND, STOP_KEYBOARD) && change_settings();

    send(COMMAND, START_KEYBOARD);
    return is_ready && tell_mouse(MOUSE_NORMAL) && tell_mouse(MOUSE_ON);
}

bool mouse_is_answering() {
    return is_answering;
}

static void end_answers() {
    is_answering = false;

    // a key that was left alone would block everything after it
    for (int i = 0; i < 16 && (port_read(STATUS) & STATUS_HAS_DATA); i++) {
        port_read(DATA);
    }
}

bool mouse_start() {
    // the answers must not go to the interrupt handler
    bool were_enabled = interrupts_disable();
    is_answering = true;

    packet_length = 0;
    moved_x = 0;
    moved_y = 0;
    is_changed = false;
    was_clicked = false;
    was_right_clicked = false;
    is_down = false;
    is_right_down = false;
    is_on = set_up();
    end_answers();

    if (were_enabled) {
        interrupts_enable();
    }
    return is_on;
}

void mouse_stop() {
    bool were_enabled = interrupts_disable();

    if (is_on) {
        is_on = false;
        is_answering = true;
        tell_mouse(MOUSE_OFF);
        end_answers();
    }
    if (were_enabled) {
        interrupts_enable();
    }
}

void mouse_handle_byte(uint8_t byte) {
    if (!is_on) {
        return;
    }

    // if a byte got lost, find the start of the next packet
    uint64_t now = timer_ms();
    if (now - last_byte_time > PACKET_TIME) {
        packet_length = 0;
    }
    last_byte_time = now;
    if (packet_length == 0 && !(byte & ALWAYS_SET)) {
        return;
    }

    packet[packet_length++] = byte;
    if (packet_length < PACKET_SIZE) {
        return;
    }
    packet_length = 0;

    if (!(packet[0] & TOO_FAR)) {
        int x = packet[1] - (packet[0] & X_IS_NEGATIVE ? 256 : 0);
        int y = packet[2] - (packet[0] & Y_IS_NEGATIVE ? 256 : 0);

        __atomic_fetch_add(&moved_x, x, __ATOMIC_SEQ_CST);
        __atomic_fetch_sub(&moved_y, y, __ATOMIC_SEQ_CST);
    }

    bool pressed = packet[0] & BUTTON_LEFT;
    if (pressed && !is_down) {
        __atomic_store_n(&was_clicked, true, __ATOMIC_SEQ_CST);
    }
    __atomic_store_n(&is_down, pressed, __ATOMIC_SEQ_CST);

    bool is_right = packet[0] & BUTTON_RIGHT;
    if (is_right && !is_right_down) {
        __atomic_store_n(&was_right_clicked, true, __ATOMIC_SEQ_CST);
    }
    is_right_down = is_right;
    __atomic_store_n(&is_changed, true, __ATOMIC_SEQ_CST);
}

bool mouse_take_change(struct MouseChange* change) {
    if (!__atomic_exchange_n(&is_changed, false, __ATOMIC_SEQ_CST)) {
        return false;
    }

    change->x = __atomic_exchange_n(&moved_x, 0, __ATOMIC_SEQ_CST);
    change->y = __atomic_exchange_n(&moved_y, 0, __ATOMIC_SEQ_CST);
    change->was_clicked = __atomic_exchange_n(&was_clicked, false, __ATOMIC_SEQ_CST);
    change->was_right_clicked = __atomic_exchange_n(&was_right_clicked, false, __ATOMIC_SEQ_CST);
    change->is_down = __atomic_load_n(&is_down, __ATOMIC_SEQ_CST);
    return true;
}
