#include "usb.h"
#include "console.h"
#include "memory.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "usb_drivers.h"
#include "usb_controller.h"

#include <stddef.h>

#define MOST_DEVICES 48
#define MOST_CONFIGURATIONS 8
#define TRIES 3

#define TIME_STEADY 100 // ms that it must be plugged in, because contacts are shaky
#define TIME_FIRST 300 // until everything that was there at the start is noticed
#define TIME_BETWEEN 200 // from one look to the next

// Questions for every device
#define TO_DEVICE 0x00
#define GET_DESCRIPTOR 6
#define SET_CONFIGURATION 9
#define ABOUT_DEVICE 1
#define ABOUT_CONFIGURATION 2
#define ABOUT_TEXT 3
#define ABOUT_INTERFACE 4
#define ABOUT_ENDPOINT 5
#define ABOUT_BURST 0x30
#define DEVICE_SIZE 18
#define CONFIGURATION_SIZE 9
#define DEVICE_NAME 15 // the number of its name
#define DEVICE_CONFIGURATIONS 17 // how many ways there are to use it
#define ENGLISH 0x0409

#define CLASS_NETWORK 2 // or a modem
#define CLASS_INPUT 3
#define CLASS_DISK 8
#define CLASS_HUB 9

// Questions for hubs
#define TO_HUB 0x20
#define TO_HUB_PORT 0x23
#define GET_STATUS 0
#define CLEAR_FEATURE 1
#define SET_FEATURE 3
#define SET_DEPTH 12
#define ABOUT_HUB 0x29
#define ABOUT_HUB_3 0x2A
#define HUB_RESET 4
#define HUB_POWER 8
#define HUB_CHANGES 16 // the first one
#define HUB_CONNECTED (1 << 0)
#define HUB_ENABLED (1 << 1)
#define HUB_IS_RESETTING (1 << 4)
#define HUB_LOW_SPEED (1 << 9)
#define HUB_HIGH_SPEED (1 << 10)

static struct UsbDevice* devices[MOST_DEVICES];
static struct Task* background_task = NULL;
static bool can_others_run = true;

void usb_keep_others_waiting() {
    can_others_run = false;
}

void usb_wait(uint32_t ms) {
    uint64_t start = timer_ms();

    do {
        if (background_task != NULL && tasks_current() == background_task && can_others_run) {
            tasks_rest_for(ms > 0 ? ms : 1);
        } else {
            __asm__ volatile ("pause");
        }
    } while (timer_ms() - start < ms);
}

const struct UsbDevice* usb_next(int* position) {
    while (*position < MOST_DEVICES) {
        const struct UsbDevice* device = devices[(*position)++];

        if (device != NULL) {
            return device;
        }
    }
    return NULL;
}

void usb_tick() {
    if (controller_try_lock()) {
        controller_poll();
        usb_input_tick();
        controller_unlock();
    }
}

// ---- What a device says about itself ----

static uint16_t get16(const uint8_t* data) {
    return data[0] | data[1] << 8;
}

static int get_numbered(struct UsbDevice* device, uint8_t type, uint16_t what, uint8_t number, uint16_t length) {
    return controller_control(device, (struct UsbRequest) { .type = USB_IN | type, .request = GET_DESCRIPTOR, .value = what << 8 | number, .length = length });
}

static int get_descriptor(struct UsbDevice* device, uint8_t type, uint16_t what, uint16_t length) {
    return get_numbered(device, type, what, 0, length);
}

// Get the next part of a list, and make sure that it is complete. NULL at the end.
static const uint8_t* next_part(const uint8_t* data, uint32_t size, uint32_t* position) {
    const uint8_t* part = data + *position;

    if (*position + 2 > size || part[0] < 2 || *position + part[0] > size) {
        return NULL;
    }
    *position += part[0];
    return part;
}

bool usb_find_endpoint(const struct UsbInterface* interface, uint8_t type, bool is_in, struct UsbEndpoint* endpoint) {
    uint32_t position = 0;
    const uint8_t* part;

    while ((part = next_part(interface->details, interface->size, &position)) != NULL) {
        if (part[1] != ABOUT_ENDPOINT || part[0] < 7 || (part[3] & 3) != type || (bool) (part[2] & USB_IN) != is_in) {
            continue;
        }
        *endpoint = (struct UsbEndpoint) {
            .address = part[2], .type = type, .packet_size = get16(part + 4) & 0x7FF, .interval = part[6],
        };
        part = next_part(interface->details, interface->size, &position);
        if (part != NULL && part[1] == ABOUT_BURST && part[0] >= 6) {
            endpoint->burst = part[2] & 15;
        }
        return true;
    }
    return false;
}

// Get the next interface with everything that belongs to it. False at the end.
static bool next_interface(const uint8_t* data, uint32_t size, uint32_t* position, struct UsbInterface* interface) {
    const uint8_t* part;

    while ((part = next_part(data, size, position)) != NULL) {
        if (part[1] != ABOUT_INTERFACE || part[0] < 9) {
            continue;
        }
        *interface = (struct UsbInterface) {
            .number = part[2], .setting = part[3], .class_code = part[5], .subclass = part[6], .protocol = part[7],
            .details = data + *position, .all = data, .all_size = size,
        };
        uint32_t end = *position;
        const uint8_t* next;
        while ((next = next_part(data, size, &end)) != NULL && next[1] != ABOUT_INTERFACE) {
            interface->size = end - *position;
        }
        return true;
    }
    return false;
}

bool usb_find_data_interface(const struct UsbInterface* interface, uint8_t number, struct UsbInterface* data) {
    struct UsbEndpoint endpoint;
    uint32_t position = 0;

    while (next_interface(interface->all, interface->all_size, &position, data)) {
        if (data->number == number && usb_find_endpoint(data, USB_BULK, true, &endpoint) && usb_find_endpoint(data, USB_BULK, false, &endpoint)) {
            return true;
        }
    }
    return false;
}

static bool start_hub(struct UsbDevice* device);

static void start_driver(struct UsbDevice* device, const struct UsbInterface* interface) {
    if (interface->class_code == CLASS_INPUT && usb_input_start(device, interface)) {
        device->kinds |= interface->protocol == 1 ? USB_KEYBOARD : USB_MOUSE;
    } else if (interface->class_code == CLASS_DISK && usb_disk_start(device, interface)) {
        device->kinds |= USB_DRIVE;
    } else if (interface->class_code == CLASS_NETWORK && usb_network_start(device, interface)) {
        device->kinds |= USB_NETWORK;
    } else if (interface->class_code == CLASS_HUB && device->num_ports == 0 && start_hub(device)) {
        device->kinds |= USB_HUB;
    }
    can_others_run = true;
}

// The name is in 2 bytes for each letter.
static void read_name(struct UsbDevice* device, uint8_t number) {
    int length = number == 0 ? 0 : controller_control(device, (struct UsbRequest) {
        .type = USB_IN | TO_DEVICE, .request = GET_DESCRIPTOR, .value = ABOUT_TEXT << 8 | number, .index = ENGLISH, .length = 255,
    });

    for (int i = 2; i + 1 < length && i / 2 < (int) sizeof(device->name); i += 2) {
        uint16_t letter = get16(device->buffer + i);

        device->name[i / 2 - 1] = letter >= ' ' && letter <= '~' ? letter : '?';
    }
}

// Every answer is in the same place, so keep what it says about its parts. NULL if it doesn't.
static uint8_t* read_parts(struct UsbDevice* device, uint8_t number, int* length) {
    if (get_numbered(device, TO_DEVICE, ABOUT_CONFIGURATION, number, CONFIGURATION_SIZE) < CONFIGURATION_SIZE) {
        return NULL;
    }
    uint16_t size = get16(device->buffer + 2);
    *length = get_numbered(device, TO_DEVICE, ABOUT_CONFIGURATION, number, size < USB_CONTROL_SIZE ? size : USB_CONTROL_SIZE);
    uint8_t* data = *length >= CONFIGURATION_SIZE ? memory_alloc(*length) : NULL;
    if (data != NULL) {
        memcpy(data, device->buffer, *length);
    }
    return data;
}

// Is there something in it that could have a driver?
static bool is_useful(const uint8_t* data, int length) {
    struct UsbInterface interface;
    uint32_t position = 0;

    while (next_interface(data, length, &position, &interface)) {
        if (interface.class_code == CLASS_INPUT || interface.class_code == CLASS_DISK || interface.class_code == CLASS_HUB
            || (interface.class_code == CLASS_NETWORK && usb_network_knows(&interface))) {
            return true;
        }
    }
    return false;
}

// Many network cards first offer a way that only their own driver knows, and then the one that
// is the same for all.
static uint8_t* choose_parts(struct UsbDevice* device, uint8_t count, int* length) {
    uint8_t* data = read_parts(device, 0, length);

    for (uint8_t i = 1; i < count && i < MOST_CONFIGURATIONS && data != NULL && !is_useful(data, *length); i++) {
        int other_length;
        uint8_t* other = read_parts(device, i, &other_length);

        if (other != NULL && is_useful(other, other_length)) {
            memory_free(data);
            *length = other_length;
            return other;
        }
        memory_free(other);
    }
    return data;
}

static bool start_parts(struct UsbDevice* device, uint8_t num_configurations) {
    struct UsbInterface interface;
    uint32_t position = 0;
    int length;
    uint8_t* data = choose_parts(device, num_configurations, &length);

    if (data == NULL) {
        return false;
    }

    bool is_ready = controller_control(device, (struct UsbRequest) { .type = TO_DEVICE, .request = SET_CONFIGURATION, .value = data[5] }) >= 0;
    while (is_ready && next_interface(data, length, &position, &interface)) {
        if (interface.setting == 0) { // drivers look for others themselves
            start_driver(device, &interface);
        }
    }
    memory_free(data);
    return is_ready;
}

// ---- Coming and going ----

static void remove_device(struct UsbDevice* device) {
    for (int i = 0; i < device->num_ports; i++) {
        if (device->ports[i].device != NULL) {
            remove_device(device->ports[i].device);
        }
    }

    usb_input_remove(device);
    usb_disk_remove(device);
    usb_network_remove(device);
    controller_remove(device);
    for (int i = 0; i < MOST_DEVICES; i++) {
        if (devices[i] == device) {
            devices[i] = NULL;
        }
    }
    memory_free(device);
}

static void empty_port(struct UsbPort* port) {
    if (port->device != NULL) {
        remove_device(port->device);
    }
    *port = (struct UsbPort) { .device = NULL };
}

// Slow devices can't be used directly at high speed. The last fast hub before them
// translates.
static void find_translator(struct UsbDevice* device) {
    const struct UsbDevice* hub = device->hub;

    if (hub == NULL || device->speed > USB_LOW_SPEED) {
        return;
    }
    if (hub->speed == USB_HIGH_SPEED) {
        device->translator = hub->slot;
        device->translator_port = device->port;
    } else {
        device->translator = hub->translator;
        device->translator_port = hub->translator_port;
    }
}

static bool introduce(struct UsbDevice* device) {
    // the first 8 bytes say how much it can send at once
    if (get_descriptor(device, TO_DEVICE, ABOUT_DEVICE, 8) < 8) {
        return false;
    }
    uint16_t size = device->speed >= USB_SUPER_SPEED ? 512 : device->buffer[7];
    return (size == 8 || size == 16 || size == 32 || size == 64 || size == 512) && controller_set_control_size(device, size)
        && get_descriptor(device, TO_DEVICE, ABOUT_DEVICE, DEVICE_SIZE) == DEVICE_SIZE;
}

// The port was just reset. Returns false if it is worth another try.
static bool add_device(struct UsbController* controller, struct UsbDevice* hub, uint8_t number, struct UsbPort* port, enum UsbSpeed speed) {
    struct UsbDevice* device = memory_alloc(sizeof(*device));
    int place = 0;

    while (place < MOST_DEVICES && devices[place] != NULL) {
        place++;
    }
    if (device == NULL || place == MOST_DEVICES) {
        memory_free(device);
        return true;
    }

    device->controller = controller;
    device->hub = hub;
    device->port = number;
    device->speed = speed;
    device->root_port = hub != NULL ? hub->root_port : number;
    device->depth = hub != NULL ? hub->depth + 1 : 0;
    device->route = hub != NULL ? hub->route | (uint32_t) number << (4 * hub->depth) : 0;
    find_translator(device);
    if (!controller_add(device)) {
        memory_free(device);
        return false;
    }
    devices[place] = device;
    port->device = device;
    bool is_fine = introduce(device);
    if (is_fine) {
        uint8_t num_configurations = device->buffer[DEVICE_CONFIGURATIONS];

        read_name(device, device->buffer[DEVICE_NAME]);
        is_fine = start_parts(device, num_configurations);
    }
    if (!is_fine) {
        remove_device(device);
        port->device = NULL;
        return false;
    }
    return true;
}

// ---- Hubs ----

static int set_hub_port(struct UsbDevice* hub, uint8_t request, uint16_t feature, uint8_t port) {
    return controller_control(hub, (struct UsbRequest) { .type = TO_HUB_PORT, .request = request, .value = feature, .index = port });
}

static bool read_hub_port(struct UsbDevice* hub, uint8_t port, uint16_t* state, uint16_t* changes) {
    if (controller_control(hub, (struct UsbRequest) { .type = USB_IN | TO_HUB_PORT, .request = GET_STATUS, .index = port, .length = 4 }) != 4) {
        return false;
    }
    *state = get16(hub->buffer);
    *changes = get16(hub->buffer + 2);
    for (int i = 0; i < 16; i++) {
        if (*changes & 1 << i) {
            set_hub_port(hub, CLEAR_FEATURE, i == 5 ? 29 : i == 6 ? 25 : i == 7 ? 26 : HUB_CHANGES + i, port);
        }
    }
    return true;
}

static bool start_hub(struct UsbDevice* hub) {
    bool is_usb_3 = hub->speed >= USB_SUPER_SPEED;

    if (hub->depth >= USB_MOST_DEPTH || get_descriptor(hub, TO_HUB, is_usb_3 ? ABOUT_HUB_3 : ABOUT_HUB, is_usb_3 ? 12 : 9) < 7) {
        return false;
    }
    uint8_t num_ports = hub->buffer[2] < USB_HUB_PORTS ? hub->buffer[2] : USB_HUB_PORTS;
    uint8_t think_time = hub->buffer[3] >> 5 & 3;
    uint32_t power_time = hub->buffer[5] * 2;

    if (!controller_set_hub(hub, num_ports, think_time)) {
        return false;
    }
    if (is_usb_3) {
        controller_control(hub, (struct UsbRequest) { .type = TO_HUB, .request = SET_DEPTH, .value = hub->depth });
    }
    for (uint8_t port = 1; port <= num_ports; port++) {
        set_hub_port(hub, SET_FEATURE, HUB_POWER, port);
    }
    usb_wait(power_time);
    hub->num_ports = num_ports;
    return true;
}

static bool reset_hub_port(struct UsbDevice* hub, uint8_t port, enum UsbSpeed* speed) {
    uint16_t state;
    uint16_t changes;

    if (set_hub_port(hub, SET_FEATURE, HUB_RESET, port) < 0) {
        return false;
    }
    for (int i = 0; i < 50; i++) {
        usb_wait(10);
        if (!read_hub_port(hub, port, &state, &changes) || !(state & HUB_CONNECTED)) {
            return false;
        }
        if (!(state & HUB_IS_RESETTING) && (state & HUB_ENABLED)) {
            usb_wait(20);
            *speed = hub->speed >= USB_SUPER_SPEED ? hub->speed : state & HUB_LOW_SPEED ? USB_LOW_SPEED : state & HUB_HIGH_SPEED ? USB_HIGH_SPEED : USB_FULL_SPEED;
            return true;
        }
    }
    return false;
}

// ---- Looking ----

static bool is_connected(struct UsbController* controller, struct UsbDevice* hub, uint8_t number) {
    uint16_t state;
    uint16_t changes;

    if (hub == NULL) {
        return controller_is_connected(controller, number);
    }
    return read_hub_port(hub, number, &state, &changes) && (state & HUB_CONNECTED);
}

// hub is NULL for the ports of the computer itself. Returns true if something new is there.
static bool look_at_port(struct UsbController* controller, struct UsbDevice* hub, uint8_t number, struct UsbPort* port, bool is_changed, bool has_any) {
    enum UsbSpeed speed;

    if (is_changed || !has_any) {
        empty_port(port);
    }
    if (!has_any || port->device != NULL || port->is_useless) {
        return false;
    }

    usb_wait(TIME_STEADY);
    for (int i = 0; i < TRIES; i++) {
        if (!is_connected(controller, hub, number)) {
            return false;
        }
        if ((hub == NULL ? controller_reset_port(controller, number, i > 0, &speed) : reset_hub_port(hub, number, &speed))
            && add_device(controller, hub, number, port, speed)) {
            break;
        }
    }
    port->is_useless = port->device == NULL;
    return port->device != NULL;
}

static bool look_at_hub(struct UsbDevice* hub) {
    bool has_new = false;

    for (uint8_t port = 1; port <= hub->num_ports; port++) {
        uint16_t state;
        uint16_t changes;

        // if it doesn't answer, it may have been pulled out itself
        if (!read_hub_port(hub, port, &state, &changes)) {
            return has_new;
        }
        has_new |= look_at_port(hub->controller, hub, port, &hub->ports[port - 1], changes & HUB_CONNECTED, state & HUB_CONNECTED);
    }
    return has_new;
}

static bool look(int num_controllers) {
    bool has_new = false;

    for (int i = 0; i < num_controllers; i++) {
        struct UsbController* controller = controller_get(i);

        for (int port = 1; port <= controller_num_ports(controller); port++) {
            bool is_changed = controller_take_change(controller, port);

            has_new |= look_at_port(controller, NULL, port, controller_port(controller, port), is_changed, controller_is_connected(controller, port));
        }
    }
    for (int i = 0; i < MOST_DEVICES; i++) {
        if (devices[i] != NULL && devices[i]->num_ports > 0) {
            has_new |= look_at_hub(devices[i]);
        }
    }
    return has_new;
}

static int num_controllers = 0;

static void run_in_background() {
    while (true) {
        look(num_controllers);
        usb_input_update();
        usb_wait(TIME_BETWEEN);
    }
}

void usb_start() {
    num_controllers = controller_start();
    if (num_controllers == 0) {
        return;
    }

    usb_wait(TIME_FIRST);
    while (look(num_controllers)) { // again, because a hub can have more behind it
    }
    usb_input_update();

    struct Task* task = tasks_new();
    if (task != NULL) {
        memcpy(task->name, "usb", 4);
        task->is_system = true;
        background_task = task;
        tasks_start(task, run_in_background);
    }
}
