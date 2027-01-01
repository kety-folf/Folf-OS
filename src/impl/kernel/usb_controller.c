#include "interrupts.h"
#include "pages.h"
#include "paging.h"
#include "string.h"
#include "timer.h"
#include "usb_controller_kinds.h"

#include <stddef.h>

// What is the same for all kinds of USB controllers. The rest is in xhci.c and ehci.c.

#define CLASS_BUS 0x0C
#define SUBCLASS_USB 0x03
#define MOST_CONTROLLERS 8

#define TIME_CONTROL 2000 // ms
#define TIME_REGISTER 1000

static const struct UsbControllerKind* const kinds[] = { &xhci_kind, &ehci_kind };
#define NUM_KINDS (int) (sizeof(kinds) / sizeof(*kinds))

static struct UsbController* controllers[MOST_CONTROLLERS];
static int num_controllers = 0;
static volatile bool is_locked = false;

static void pause() {
    __asm__ volatile ("pause");
}

// ---- The lock ----

// The timer interrupt and the other processors use the controllers too.
bool controller_try_lock() {
    return !__atomic_exchange_n(&is_locked, true, __ATOMIC_ACQUIRE);
}

void controller_lock() {
    while (!controller_try_lock()) {
        pause();
    }
}

void controller_unlock() {
    __atomic_store_n(&is_locked, false, __ATOMIC_RELEASE);
}

bool usb_lock() {
    bool were_enabled = interrupts_disable();

    controller_lock();
    return were_enabled;
}

void usb_unlock(bool were_enabled) {
    controller_unlock();
    if (were_enabled) {
        interrupts_enable();
    }
}

// ---- Help for the drivers ----

void* usb_get_page(bool can_use_64_bits) {
    void* page = can_use_64_bits ? pages_alloc(1) : pages_alloc_low(1);

    if (page != NULL) {
        memset(page, 0, PAGE_SIZE);
    }
    return page;
}

void usb_free_page(volatile void* page) {
    if (page != NULL) {
        pages_free((void*) page, 1);
    }
}

bool usb_wait_until(volatile uint32_t* place, uint32_t bits, bool are_set) {
    uint64_t start = timer_ms();

    while (((*place & bits) != 0) != are_set) {
        if (timer_ms() - start > TIME_REGISTER) {
            return false;
        }
        pause();
    }
    return true;
}

void usb_pipe_done(struct UsbPipe* pipe, int problem) {
    pipe->problem = problem;
    __asm__ volatile ("" : : : "memory");
    pipe->is_waiting = false;
}

// ---- Controllers ----

int controller_start() {
    struct PciDevice device;
    uint32_t position = 0;

    while (num_controllers < MOST_CONTROLLERS && pci_next(&position, &device)) {
        for (int i = 0; i < NUM_KINDS; i++) {
            if (device.class_code != CLASS_BUS || device.subclass != SUBCLASS_USB || device.interface != kinds[i]->interface) {
                continue;
            }

            uint64_t address = pci_memory_address(&device, 0);
            if (address == 0 || !paging_add_device(address, kinds[i]->memory_size)) {
                continue;
            }
            pci_enable(&device);
            struct UsbController* controller = kinds[i]->start(&device, address);
            if (controller != NULL) {
                controller->kind = kinds[i];
                controllers[num_controllers++] = controller;
            }
        }
    }
    return num_controllers;
}

struct UsbController* controller_get(int number) {
    return controllers[number];
}

void controller_poll() {
    for (int i = 0; i < num_controllers; i++) {
        controllers[i]->kind->poll(controllers[i]);
    }
}

// ---- Ports ----

int controller_num_ports(const struct UsbController* controller) {
    return controller->num_ports;
}

struct UsbPort* controller_port(struct UsbController* controller, int port) {
    return &controller->ports[port];
}

bool controller_is_connected(struct UsbController* controller, int port) {
    return controller->kind->is_connected(controller, port);
}

bool controller_take_change(struct UsbController* controller, int port) {
    return controller->kind->take_change(controller, port);
}

bool controller_reset_port(struct UsbController* controller, int port, bool is_retry, enum UsbSpeed* speed) {
    return controller->kind->reset_port(controller, port, is_retry, speed);
}

// ---- Devices ----

bool controller_add(struct UsbDevice* device) {
    return device->controller->kind->add(device);
}

void controller_remove(struct UsbDevice* device) {
    device->controller->kind->remove(device);
}

bool controller_set_control_size(struct UsbDevice* device, uint16_t packet_size) {
    return packet_size == device->pipes[0].packet_size || device->controller->kind->set_control_size(device, packet_size);
}

bool controller_set_hub(struct UsbDevice* device, uint8_t num_ports, uint8_t think_time) {
    return device->controller->kind->set_hub(device, num_ports, think_time);
}

struct UsbPipe* controller_open(struct UsbDevice* device, const struct UsbEndpoint* endpoint) {
    uint32_t number = (endpoint->address & 15) * 2 + ((endpoint->address & USB_IN) != 0);
    struct UsbPipe* pipe = NULL;

    for (int i = 1; i < USB_PIPES; i++) {
        if (device->pipes[i].number == number) {
            return NULL; // the device says something strange
        }
        if (device->pipes[i].number == 0 && pipe == NULL) {
            pipe = &device->pipes[i];
        }
    }
    if (number < 2 || pipe == NULL || endpoint->packet_size == 0 || endpoint->packet_size > 1024) {
        return NULL;
    }

    pipe->device = device;
    pipe->address = endpoint->address;
    pipe->packet_size = endpoint->packet_size;
    pipe->is_waiting = false;
    pipe->number = number;
    if (!device->controller->kind->open(pipe, endpoint)) {
        pipe->number = 0;
        return NULL;
    }
    return pipe;
}

// ---- Transfers ----

static bool is_alive(struct UsbController* controller) {
    return controller->kind->is_alive(controller);
}

// is_control: others may run meanwhile, if usb.c allows that
static int wait_for(struct UsbPipe* pipe, uint32_t length, uint32_t most_ms, bool is_control) {
    struct UsbController* controller = pipe->device->controller;
    uint64_t start = timer_ms();

    while (pipe->is_waiting) {
        bool were_enabled = usb_lock();

        controller->kind->poll(controller);
        usb_unlock(were_enabled);
        if (!pipe->is_waiting) {
            break;
        }
        if (timer_ms() - start > most_ms || !is_alive(controller)) {
            controller_clean(pipe);
            pipe->is_waiting = false;
            return USB_FAILED;
        }
        if (is_control) {
            usb_wait(0);
        } else {
            pause();
        }
    }
    return controller_heard(pipe, length);
}

int controller_control(struct UsbDevice* device, struct UsbRequest request) {
    struct UsbPipe* pipe = &device->pipes[0];

    if (request.length > USB_CONTROL_SIZE || !is_alive(device->controller)) {
        return USB_FAILED;
    }

    bool were_enabled = usb_lock();
    pipe->left = 0;
    pipe->is_waiting = true;
    device->controller->kind->ask(device, request);
    usb_unlock(were_enabled);

    int result = wait_for(pipe, request.length, TIME_CONTROL, true);
    if (result < 0) {
        controller_clean(pipe);
    }
    return result;
}

void controller_listen(struct UsbPipe* pipe, void* data, uint32_t length) {
    pipe->left = 0;
    pipe->is_waiting = true;
    pipe->device->controller->kind->move(pipe, data, length);
}

bool controller_is_heard(const struct UsbPipe* pipe) {
    return !pipe->is_waiting;
}

int controller_heard(const struct UsbPipe* pipe, uint32_t length) {
    if (pipe->problem != 0) {
        return pipe->problem;
    }
    return pipe->left <= length ? length - pipe->left : 0;
}

int controller_transfer(struct UsbPipe* pipe, void* data, uint32_t length, uint32_t most_ms) {
    if (!is_alive(pipe->device->controller)) {
        return USB_FAILED;
    }

    bool were_enabled = usb_lock();
    controller_listen(pipe, data, length);
    usb_unlock(were_enabled);
    return wait_for(pipe, length, most_ms, false);
}

bool controller_clean(struct UsbPipe* pipe) {
    return pipe->device->controller->kind->clean(pipe);
}
