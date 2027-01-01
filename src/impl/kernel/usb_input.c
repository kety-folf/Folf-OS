#include "interrupts.h"
#include "keyboard.h"
#include "mouse.h"
#include "string.h"
#include "timer.h"
#include "usb_drivers.h"
#include "usb_keys.h"
#include "usb_controller.h"

#include <stddef.h>

// Keyboards and mice. Each has its own way to say what happens, but nearly all also know a
// simple one that is the same everywhere, made for a BIOS. We ask for that.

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
    uint8_t lights;
};

static struct Input inputs[MOST_INPUTS];

bool usb_input_start(struct UsbDevice* device, const struct UsbInterface* interface) {
    struct UsbEndpoint endpoint;
    struct Input* input = NULL;
    bool is_mouse = interface->protocol == PROTOCOL_MOUSE;

    for (int i = 0; i < MOST_INPUTS && input == NULL; i++) {
        input = inputs[i].device == NULL ? &inputs[i] : NULL;
    }
    if (input == NULL || interface->subclass != SUBCLASS_SIMPLE || (!is_mouse && interface->protocol != PROTOCOL_KEYBOARD)
        || !usb_find_endpoint(interface, USB_INTERRUPT, true, &endpoint) || endpoint.packet_size > USB_PIPE_BUFFER) {
        return false;
    }
    if (controller_control(device, (struct UsbRequest) { .type = TO_INTERFACE, .request = SET_PROTOCOL, .index = interface->number }) < 0) {
        return false;
    }
    // only when something changes. Not every device knows this.
    controller_control(device, (struct UsbRequest) { .type = TO_INTERFACE, .request = SET_IDLE, .index = interface->number });

    struct UsbPipe* pipe = controller_open(device, &endpoint);
    if (pipe == NULL) {
        return false;
    }
    *input = (struct Input) {
        .pipe = pipe, .interface = interface->number, .is_mouse = is_mouse, .size = endpoint.packet_size,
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
            if (length >= 3 && input->is_mouse) {
                mouse_move(MOUSE_USB, (int8_t) input->data[1], (int8_t) input->data[2], input->data[0]);
            } else if (length > 0 && !input->is_mouse) {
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
