#include "mouse.h"
#include "interrupts.h"
#include "port.h"
#include "timer.h"

#include <stddef.h>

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
#define MOUSE_RATE 0xF3 // and then how often it sends something each second
#define MOUSE_KIND 0xF2
#define MOUSE_ON 0xF4
#define MOUSE_OFF 0xF5
#define MOUSE_OK 0xFA

#define TRIES 50000 // reading a port takes about 1 microsecond

// What it sends: these, then how far it moved right, then up
#define ALWAYS_SET (1 << 3)
#define X_IS_NEGATIVE (1 << 4)
#define Y_IS_NEGATIVE (1 << 5)
#define TOO_FAR (3 << 6)
#define PACKET_SIZE 3
#define WHEEL_PACKET_SIZE 4
#define KIND_WHEEL 3
#define PACKET_TIME 50 // ms. Bytes further apart don't belong together.

static volatile bool is_on = false; // the PS/2 one
static volatile bool is_wanted = false;
static volatile int num_others = 0;
static volatile bool is_answering = false;
static uint8_t packet[WHEEL_PACKET_SIZE];
static int packet_size = PACKET_SIZE;
static int packet_length = 0;
static uint64_t last_byte_time = 0;

// Changed by the interrupt handler, maybe on another processor
static int moved_x = 0;
static int moved_y = 0;
static int turned = 0;
static bool is_changed = false;
static bool was_clicked = false;
static bool was_right_clicked = false;
static int speed = MOUSE_NORMAL_SPEED;
static bool is_wheel_reversed = false;
static bool is_left_handed = false;
static int rest_x = 0; // what was too little to move the pointer
static int rest_y = 0;
static uint8_t buttons_down[2]; // of each kind, only used by the interrupt handler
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
    for (int i = 0; i < 2 * WHEEL_PACKET_SIZE; i++) {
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

// A mouse with a wheel only says so, and sends it, after these three rates in a row.
static bool find_wheel() {
    static const uint8_t rates[] = { 200, 100, 80 };

    for (size_t i = 0; i < sizeof(rates); i++) {
        if (!tell_mouse(MOUSE_RATE) || !tell_mouse(rates[i])) {
            return false;
        }
    }
    bool has_wheel = tell_mouse(MOUSE_KIND) && receive(true) == KIND_WHEEL;
    return tell_mouse(MOUSE_RATE) && tell_mouse(100) && has_wheel; // the normal one
}

static bool set_up() {
    // no keys meanwhile, because they arrive in the same place as the settings
    bool is_ready = send(COMMAND, CONNECT_MOUSE) && send(COMMAND, STOP_KEYBOARD) && change_settings();

    send(COMMAND, START_KEYBOARD);
    if (!is_ready || !tell_mouse(MOUSE_NORMAL)) {
        return false;
    }
    packet_size = find_wheel() ? WHEEL_PACKET_SIZE : PACKET_SIZE;
    return tell_mouse(MOUSE_ON);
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

void mouse_set_options(int new_speed, bool should_reverse_wheel, bool should_swap) {
    speed = new_speed;
    is_wheel_reversed = should_reverse_wheel;
    is_left_handed = should_swap;
}

bool mouse_start() {
    mouse_set_options(MOUSE_NORMAL_SPEED, false, false);

    // the answers must not go to the interrupt handler
    bool were_enabled = interrupts_disable();
    is_answering = true;

    packet_length = 0;
    moved_x = 0;
    moved_y = 0;
    turned = 0;
    is_changed = false;
    was_clicked = false;
    was_right_clicked = false;
    is_down = false;
    buttons_down[MOUSE_PS2] = 0;
    buttons_down[MOUSE_USB] = 0;
    is_on = set_up();
    end_answers();
    is_wanted = true;

    if (were_enabled) {
        interrupts_enable();
    }
    return is_on || num_others > 0;
}

void mouse_stop() {
    bool were_enabled = interrupts_disable();

    is_wanted = false;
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

void mouse_count_others(int change) {
    num_others += change;
}

void mouse_move(int kind, int x, int y, uint8_t buttons) {
    uint8_t before = buttons_down[0] | buttons_down[1];

    if (!is_wanted) {
        return;
    }
    __atomic_fetch_add(&moved_x, x, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(&moved_y, y, __ATOMIC_SEQ_CST);

    if (is_left_handed) {
        buttons = (buttons & MOUSE_BUTTON_LEFT ? MOUSE_BUTTON_RIGHT : 0) | (buttons & MOUSE_BUTTON_RIGHT ? MOUSE_BUTTON_LEFT : 0);
    }
    buttons_down[kind] = buttons;
    buttons = buttons_down[0] | buttons_down[1];
    if (buttons & ~before & MOUSE_BUTTON_LEFT) {
        __atomic_store_n(&was_clicked, true, __ATOMIC_SEQ_CST);
    }
    if (buttons & ~before & MOUSE_BUTTON_RIGHT) {
        __atomic_store_n(&was_right_clicked, true, __ATOMIC_SEQ_CST);
    }
    __atomic_store_n(&is_down, (buttons & MOUSE_BUTTON_LEFT) != 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&is_changed, true, __ATOMIC_SEQ_CST);
}

void mouse_turn(int steps) {
    if (is_wanted && steps != 0) {
        __atomic_fetch_add(&turned, steps, __ATOMIC_SEQ_CST);
        __atomic_store_n(&is_changed, true, __ATOMIC_SEQ_CST);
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
    if (packet_length < packet_size) {
        return;
    }
    packet_length = 0;

    bool is_too_far = packet[0] & TOO_FAR;
    int x = packet[1] - (packet[0] & X_IS_NEGATIVE ? 256 : 0);
    int y = packet[2] - (packet[0] & Y_IS_NEGATIVE ? 256 : 0);

    mouse_move(MOUSE_PS2, is_too_far ? 0 : x, is_too_far ? 0 : -y, packet[0] & (MOUSE_BUTTON_LEFT | MOUSE_BUTTON_RIGHT));
    if (packet_size == WHEEL_PACKET_SIZE) {
        mouse_turn((int8_t) packet[3]);
    }
}

// Slow movements must not get lost when the pointer is slower than the mouse.
static int use_speed(int moved, int* rest) {
    static const int factors[] = { 1, 2, 4, 6, 9 }; // of 4
    int total = moved * factors[speed - 1] + *rest;

    *rest = total % 4;
    return total / 4;
}

bool mouse_take_change(struct MouseChange* change) {
    if (!__atomic_exchange_n(&is_changed, false, __ATOMIC_SEQ_CST)) {
        return false;
    }

    change->x = use_speed(__atomic_exchange_n(&moved_x, 0, __ATOMIC_SEQ_CST), &rest_x);
    change->y = use_speed(__atomic_exchange_n(&moved_y, 0, __ATOMIC_SEQ_CST), &rest_y);
    change->was_clicked = __atomic_exchange_n(&was_clicked, false, __ATOMIC_SEQ_CST);
    change->was_right_clicked = __atomic_exchange_n(&was_right_clicked, false, __ATOMIC_SEQ_CST);
    change->wheel = __atomic_exchange_n(&turned, 0, __ATOMIC_SEQ_CST) * (is_wheel_reversed ? -1 : 1);
    change->is_down = __atomic_load_n(&is_down, __ATOMIC_SEQ_CST);
    return true;
}
