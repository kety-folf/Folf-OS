#include "interrupts.h"
#include "keyboard.h"
#include "mouse.h"
#include "string.h"
#include "timer.h"
#include "usb_drivers.h"
#include "usb_keys.h"
#include "usb_mouse.h"
#include "usb_controller.h"

#include <stddef.h>

// Keyboards and mice. Each has its own way to say what happens, but nearly all also know a
// simple one that is the same everywhere, made for a BIOS. We ask for that, except from a mouse
// that we understand: the simple way has no wheel.

#define MOST_INPUTS 8
#define MOST_PROBLEMS 10 // in a row, and then we stop listening

#define SUBCLASS_SIMPLE 1
#define PROTOCOL_KEYBOARD 1
#define PROTOCOL_MOUSE 2

#define TO_INTERFACE 0x21
#define TO_ENDPOINT 0x02
#define CLEAR_FEATURE 1
#define SET_REPORT 9
#define SET_IDLE 10
#define SET_PROTOCOL 11
#define PROTOCOL_SIMPLE 0
#define PROTOCOL_OWN 1
#define GET_DESCRIPTOR 6
#define FROM_INTERFACE 0x81
#define ABOUT_INPUT 0x21
#define ABOUT_MESSAGES 0x22
#define REPORT_LIGHTS 0x0200

#define LIGHT_NUM_LOCK (1 << 0) // the number pad always types numbers
#define LIGHT_CAPS_LOCK (1 << 1)

struct Input {
    struct UsbDevice* volatile device; // NULL if this isn't used
    struct UsbPipe* pipe;
    uint8_t interface;
    bool is_mouse;
    uint8_t* data;
    uint32_t size;
    volatile bool is_stuck;
    int problems;
    struct UsbKeys keys;
    struct MouseReport report; // size 0 for the simple way
    uint8_t lights;
};

static struct Input inputs[MOST_INPUTS];

static int set_protocol(struct UsbDevice* device, uint8_t interface, uint16_t protocol) {
    return controller_control(device, (struct UsbRequest) { .type = TO_INTERFACE, .request = SET_PROTOCOL, .value = protocol, .index = interface });
}

// How long is the description of its messages? 0 if there is none.
static uint16_t find_description(const struct UsbInterface* interface) {
    for (uint32_t place = 0; place + 9 <= interface->size && interface->details[place] >= 2; place += interface->details[place]) {
        const uint8_t* part = interface->details + place;

        if (part[1] == ABOUT_INPUT && part[0] >= 9 && part[6] == ABOUT_MESSAGES) {
            return part[7] | part[8] << 8;
        }
    }
    return 0;
}

// Let a mouse use its own messages, if we understand them.
static bool start_own_messages(struct UsbDevice* device, const struct UsbInterface* interface, uint16_t most, struct MouseReport* report) {
    uint16_t length = find_description(interface);

    if (length == 0 || length > USB_CONTROL_SIZE) {
        return false;
    }
    int size = controller_control(device, (struct UsbRequest) {
        .type = FROM_INTERFACE, .request = GET_DESCRIPTOR, .value = ABOUT_MESSAGES << 8, .index = interface->number, .length = length,
    });
    return size == length && usb_mouse_understand(device->buffer, size, report) && report->size <= most
        && set_protocol(device, interface->number, PROTOCOL_OWN) >= 0;
}

bool usb_input_start(struct UsbDevice* device, const struct UsbInterface* interface) {
    struct UsbEndpoint endpoint;
    struct Input* input = NULL;
    struct MouseReport report;
    bool is_mouse = interface->protocol == PROTOCOL_MOUSE;

    for (int i = 0; i < MOST_INPUTS && input == NULL; i++) {
        input = inputs[i].device == NULL ? &inputs[i] : NULL;
    }
    if (input == NULL || interface->subclass != SUBCLASS_SIMPLE || (!is_mouse && interface->protocol != PROTOCOL_KEYBOARD)
        || !usb_find_endpoint(interface, USB_INTERRUPT, true, &endpoint) || endpoint.packet_size > USB_PIPE_BUFFER) {
        return false;
    }
    if (!is_mouse || !start_own_messages(device, interface, endpoint.packet_size, &report)) {
        report.size = 0;
        if (set_protocol(device, interface->number, PROTOCOL_SIMPLE) < 0) {
            return false;
        }
    }
    // only when something changes. Not every device knows this.
    controller_control(device, (struct UsbRequest) { .type = TO_INTERFACE, .request = SET_IDLE, .index = interface->number });

    struct UsbPipe* pipe = controller_open(device, &endpoint);
    if (pipe == NULL) {
        return false;
    }
    *input = (struct Input) {
        .pipe = pipe, .interface = interface->number, .is_mouse = is_mouse, .size = endpoint.packet_size,
        .report = report,
        .data = device->buffer + USB_DRIVER_BUFFER + (pipe - device->pipes) * USB_PIPE_BUFFER,
    };

    bool were_enabled = interrupts_disable();
    controller_lock();
    controller_listen(pipe, input->data, input->size);
    input->device = device;
    if (is_mouse) {
        mouse_count_others(1);
    } else {
        keyboard_count_others(1);
    }
    controller_unlock();
    if (were_enabled) {
        interrupts_enable();
    }
    return true;
}

void usb_input_remove(struct UsbDevice* device) {
    static const uint8_t nothing[USB_KEYS_SIZE] = { 0 };
    bool were_enabled = interrupts_disable();

    controller_lock();
    for (int i = 0; i < MOST_INPUTS; i++) {
        if (inputs[i].device != device) {
            continue;
        }
        // let go of everything, or it would stay pressed forever
        if (inputs[i].is_mouse) {
            mouse_move(MOUSE_USB, 0, 0, 0);
            mouse_count_others(-1);
        } else {
            usb_keys_handle(&inputs[i].keys, nothing, sizeof(nothing), 0);
            keyboard_count_others(-1);
        }
        inputs[i].device = NULL;
    }
    controller_unlock();
    if (were_enabled) {
        interrupts_enable();
    }
}

static void handle_mouse(const struct Input* input, int length) {
    const uint8_t* data = input->data;
    struct MouseMessage message;

    if (input->report.size > 0) {
        if (usb_mouse_read(&input->report, data, length, &message)) {
            mouse_move(MOUSE_USB, message.x, message.y, message.buttons);
            mouse_turn(message.wheel);
        }
    } else if (length >= 3) {
        mouse_move(MOUSE_USB, (int8_t) data[1], (int8_t) data[2], data[0]);
    }
}

void usb_input_tick() {
    uint64_t now = timer_ms();

    for (int i = 0; i < MOST_INPUTS; i++) {
        struct Input* input = &inputs[i];

        if (input->device == NULL || input->is_stuck) {
            continue;
        }
        if (controller_is_heard(input->pipe)) {
            int length = controller_heard(input->pipe, input->size);

            if (length < 0) {
                input->is_stuck = true; // usb_input_update helps
                continue;
            }
            input->problems = 0;
            if (input->is_mouse) {
                handle_mouse(input, length);
            } else if (length > 0) {
                usb_keys_handle(&input->keys, input->data, length, now);
            }
            controller_listen(input->pipe, input->data, input->size);
        }
        if (!input->is_mouse) {
            usb_keys_repeat(&input->keys, now);
        }
    }
}

static void restart(struct Input* input) {
    input->problems++;
    controller_control(input->device, (struct UsbRequest) { .type = TO_ENDPOINT, .request = CLEAR_FEATURE, .index = input->pipe->address });
    if (!controller_clean(input->pipe)) {
        return;
    }

    bool were_enabled = interrupts_disable();
    controller_lock();
    controller_listen(input->pipe, input->data, input->size);
    input->is_stuck = false;
    controller_unlock();
    if (were_enabled) {
        interrupts_enable();
    }
}

void usb_input_update() {
    uint8_t lights = LIGHT_NUM_LOCK | (keyboard_is_caps_lock_on() ? LIGHT_CAPS_LOCK : 0);

    for (int i = 0; i < MOST_INPUTS; i++) {
        struct Input* input = &inputs[i];

        if (input->device != NULL && input->is_stuck && input->problems < MOST_PROBLEMS) {
            restart(input);
        }
        if (input->device != NULL && !input->is_mouse && input->lights != lights) {
            input->lights = lights; // only once, even if it has none
            input->device->buffer[0] = lights;
            controller_control(input->device, (struct UsbRequest) { .type = TO_INTERFACE, .request = SET_REPORT, .value = REPORT_LIGHTS, .index = input->interface, .length = 1 });
        }
    }
}
