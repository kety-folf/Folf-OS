#include "xhci.h"
#include "interrupts.h"
#include "pages.h"
#include "paging.h"
#include "pci.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// We write what to do in lists in memory ("rings"), one for each pipe and one for the
// controller itself. It reads them by itself, and writes what happened in a list of events.
// We look at that list, so it needs no interrupts.

#define CLASS_BUS 0x0C
#define SUBCLASS_USB 0x03
#define INTERFACE_XHCI 0x30
#define XHCI_SIZE 0x10000
#define MAX_CONTROLLERS 4
#define MAX_SLOTS 64
#define MAX_PORTS 64

// ---- Registers, in 4 bytes ----

#define SIZES_1 (0x04 / 4)
#define SIZES_2 (0x08 / 4)
#define ABILITIES (0x10 / 4)
#define DOORBELLS_AT (0x14 / 4)
#define RUNTIME_AT (0x18 / 4)
#define CAN_USE_64_BITS (1u << 0)
#define HAS_BIG_CONTEXTS (1u << 2)

// These are after the ones above
#define COMMAND (0x00 / 4)
#define STATUS (0x04 / 4)
#define PAGE_SIZES (0x08 / 4)
#define COMMAND_RING (0x18 / 4)
#define DEVICE_LIST (0x30 / 4)
#define CONFIG (0x38 / 4)
#define PORTS (0x400 / 4)
#define PORT_STEP 4
#define COMMAND_RUN (1u << 0)
#define COMMAND_RESET (1u << 1)
#define STATUS_STOPPED (1u << 0)
#define STATUS_BROKEN (1u << 2 | 1u << 12)
#define STATUS_NOT_READY (1u << 11)

// And for events
#define EVENTS (0x20 / 4)
#define EVENTS_CONTROL 0
#define EVENTS_SIZE 2
#define EVENTS_TABLE 4
#define EVENTS_DONE 6
#define EVENTS_ARE_HANDLED (1u << 3)

#define PORT_CONNECTED (1u << 0)
#define PORT_ENABLED (1u << 1)
#define PORT_RESET (1u << 4)
#define PORT_POWER (1u << 9)
#define PORT_SPEED(value) ((value) >> 10 & 15)
#define PORT_KEEP (PORT_POWER | 3u << 14 | 7u << 25)
#define PORT_CONNECTION_CHANGED (1u << 17)
#define PORT_CHANGES (0x7Fu << 17)
#define PORT_FULL_RESET (1u << 31) // only for USB 3

// A list of what else it can do
#define EXTRA_OWNER 1
#define EXTRA_PORTS 2
#define OWNER_BIOS (1u << 16)
#define OWNER_US (1u << 24)
#define BIOS_KEEP 0x000E1FEEu // the rest makes the BIOS do things
#define BIOS_EVENTS (7u << 29)

// ---- What is in the rings ----

#define PARTS 256 // in a page, and the last one of our rings leads back to the start
#define PART_WORDS 4

#define KIND(number) ((uint32_t) (number) << 10)
#define KIND_OF(control) ((control) >> 10 & 63)
#define DATA 1
#define CONTROL_SETUP 2
#define CONTROL_DATA 3
#define CONTROL_STATUS 4
#define LINK 6
#define ENABLE_SLOT 9
#define DISABLE_SLOT 10
#define ADDRESS_DEVICE 11
#define OPEN_PIPES 12
#define CHANGE_DEVICE 13
#define RESET_PIPE 14
#define STOP_PIPE 15
#define MOVE_PIPE 16
#define EVENT_TRANSFER 32
#define EVENT_COMMAND 33

#define ROUND_BIT (1u << 0)
#define LINK_TURNS (1u << 1)
#define TELL_IF_SHORT (1u << 2)
#define TELL_AT_END (1u << 5)
#define DATA_IS_INSIDE (1u << 6)
#define DIRECTION_IN (1u << 16)

#define RESULT_GOOD 1
#define RESULT_STALLED 6
#define RESULT_SHORT 13

#define PIPE_CONTROL 4
#define PIPE_IS_STUCK 2
#define PIPE_IS_RUNNING 1

#define TIME_COMMAND 2000 // ms
#define TIME_CONTROL 2000
#define TIME_RESET 1000

struct UsbController {
    volatile uint32_t* abilities;
    volatile uint32_t* registers;
    volatile uint32_t* events_registers;
    volatile uint32_t* doorbells;
    bool is_broken;
    bool can_use_64_bits;
    uint32_t context_words; // 8 or 16
    int num_ports;

    uint64_t* devices; // what the controller knows about each slot
    struct UsbPipe commands; // not a real pipe, but it has a ring too
    volatile uint32_t* events;
    uint32_t next_event;
    uint32_t event_round;

    struct UsbDevice* slots[MAX_SLOTS + 1];
    bool is_usb_3[MAX_PORTS + 1];
    struct UsbPort ports[MAX_PORTS + 1];
};

// A command that we wait for
struct Waiting {
    uint64_t part;
    volatile bool is_done;
    volatile uint8_t result;
    volatile uint8_t slot;
};

#define MOST_WAITING 4

static struct UsbController controllers[MAX_CONTROLLERS];
static int num_controllers = 0;
static struct Waiting* waiting[MOST_WAITING];
static volatile bool is_locked = false;

static void barrier() {
    __asm__ volatile ("" : : : "memory");
}

static void pause() {
    __asm__ volatile ("pause");
}

// ---- The lock ----

// The timer interrupt and the other processors use the rings too.
bool xhci_try_lock() {
    return !__atomic_exchange_n(&is_locked, true, __ATOMIC_ACQUIRE);
}

void xhci_lock() {
    while (!xhci_try_lock()) {
        pause();
    }
}

void xhci_unlock() {
    __atomic_store_n(&is_locked, false, __ATOMIC_RELEASE);
}

static bool lock() {
    bool were_enabled = interrupts_disable();

    xhci_lock();
    return were_enabled;
}

static void unlock(bool were_enabled) {
    xhci_unlock();
    if (were_enabled) {
        interrupts_enable();
    }
}

// ---- Rings ----

// A cleared page that the controller can use, or NULL
static void* get_page(const struct UsbController* controller) {
    void* page = pages_alloc(1);

    if (page != NULL && !controller->can_use_64_bits && (uint64_t) page >= 1ull << 32) {
        pages_free(page, 1);
        return NULL;
    }
    if (page != NULL) {
        memset(page, 0, PAGE_SIZE);
    }
    return page;
}

static void free_page(volatile void* page) {
    if (page != NULL) {
        pages_free((void*) page, 1);
    }
}

static bool make_ring(const struct UsbController* controller, struct UsbPipe* pipe) {
    pipe->ring = get_page(controller);
    pipe->next = 0;
    pipe->round = 1;
    return pipe->ring != NULL;
}

// Put something in a ring, and return where it is. Only while locked.
static uint64_t add_part(struct UsbPipe* pipe, uint64_t data, uint32_t details, uint32_t control) {
    volatile uint32_t* part = pipe->ring + pipe->next * PART_WORDS;

    part[0] = data;
    part[1] = data >> 32;
    part[2] = details;
    barrier();
    part[3] = control | pipe->round; // from now on, the controller may use it
    barrier();

    if (++pipe->next == PARTS - 1) {
        volatile uint32_t* link = pipe->ring + (PARTS - 1) * PART_WORDS;

        link[0] = (uint64_t) pipe->ring;
        link[1] = (uint64_t) pipe->ring >> 32;
        link[2] = 0;
        barrier();
        link[3] = KIND(LINK) | LINK_TURNS | pipe->round;
        pipe->next = 0;
        pipe->round = !pipe->round;
    }
    return (uint64_t) part;
}

static void write_address(volatile uint32_t* place, uint64_t address) {
    place[0] = address;
    place[1] = address >> 32;
}

// ---- Events ----

static void handle_transfer(struct UsbController* controller, uint64_t part, uint32_t details, uint32_t control) {
    uint32_t slot = control >> 24;
    uint32_t number = control >> 16 & 31;
    uint8_t result = details >> 24;

    if (slot == 0 || slot > MAX_SLOTS || controller->slots[slot] == NULL) {
        return;
    }
    for (int i = 0; i < USB_PIPES; i++) {
        struct UsbPipe* pipe = &controller->slots[slot]->pipes[i];

        if (pipe->number != number || !pipe->is_waiting) {
            continue;
        }
        if (part != pipe->last && (result == RESULT_GOOD || result == RESULT_SHORT)) {
            pipe->left = details & 0xFFFFFF; // the data was short, and the last part will follow
            return;
        }
        if (part == pipe->last && number != 1) {
            pipe->left = details & 0xFFFFFF;
        }
        pipe->result = result;
        barrier();
        pipe->is_waiting = false;
        return;
    }
}

static void handle_events(struct UsbController* controller) {
    bool has_any = false;

    while (!controller->is_broken) {
        volatile uint32_t* event = controller->events + controller->next_event * PART_WORDS;
        uint32_t control = event[3];

        if ((control & ROUND_BIT) != controller->event_round) {
            break;
        }
        barrier();
        uint64_t part = event[0] | (uint64_t) event[1] << 32;
        uint32_t details = event[2];

        if (KIND_OF(control) == EVENT_TRANSFER) {
            handle_transfer(controller, part, details, control);
        } else if (KIND_OF(control) == EVENT_COMMAND) {
            for (int i = 0; i < MOST_WAITING; i++) {
                if (waiting[i] != NULL && waiting[i]->part == part) {
                    waiting[i]->result = details >> 24;
                    waiting[i]->slot = control >> 24;
                    barrier();
                    waiting[i]->is_done = true;
                    waiting[i] = NULL;
                }
            }
        }

        if (++controller->next_event == PARTS) {
            controller->next_event = 0;
            controller->event_round = !controller->event_round;
        }
        has_any = true;
    }
    if (has_any) {
        write_address(controller->events_registers + EVENTS_DONE, (uint64_t) (controller->events + controller->next_event * PART_WORDS) | EVENTS_ARE_HANDLED);
    }
}

void xhci_poll() {
    for (int i = 0; i < num_controllers; i++) {
        handle_events(&controllers[i]);
    }
}

static void poll_locked(struct UsbController* controller) {
    bool were_enabled = lock();

    handle_events(controller);
    unlock(were_enabled);
}

static bool is_alive(struct UsbController* controller) {
    uint32_t status = controller->registers[STATUS];

    // all bits are set if it isn't there any more
    if (status == 0xFFFFFFFF || (status & STATUS_BROKEN)) {
        controller->is_broken = true;
    }
    return !controller->is_broken;
}

// Returns the result, or 0 if there was none.
static uint8_t run_command(struct UsbController* controller, uint64_t data, uint32_t control, uint8_t* slot) {
    struct Waiting command = { .is_done = false };
    uint64_t start = timer_ms();
    bool were_enabled;
    int place = 0;

    if (!is_alive(controller)) {
        return 0;
    }
    were_enabled = lock();
    while (place < MOST_WAITING && waiting[place] != NULL) {
        place++;
    }
    if (place == MOST_WAITING) {
        unlock(were_enabled);
        return 0;
    }
    waiting[place] = &command;
    command.part = add_part(&controller->commands, data, 0, control);
    controller->doorbells[0] = 0;
    unlock(were_enabled);

    while (!command.is_done && timer_ms() - start <= TIME_COMMAND) {
        poll_locked(controller);
        if (!command.is_done) {
            usb_wait(0);
        }
    }

    were_enabled = lock();
    if (!command.is_done) {
        waiting[place] = NULL;
        controller->is_broken = true; // it should always answer
    }
    unlock(were_enabled);
    if (slot != NULL) {
        *slot = command.slot;
    }
    return command.is_done ? command.result : 0;
}

static bool run_for_device(struct UsbDevice* device, uint32_t kind, uint32_t number, uint64_t data) {
    return run_command(device->controller, data, KIND(kind) | number << 16 | (uint32_t) device->slot << 24, NULL) == RESULT_GOOD;
}

// ---- Transfers ----

static void ring_doorbell(struct UsbPipe* pipe) {
    barrier();
    pipe->device->controller->doorbells[pipe->device->slot] = pipe->number;
}

static int get_result(const struct UsbPipe* pipe, uint32_t length) {
    if (pipe->result == RESULT_GOOD || pipe->result == RESULT_SHORT) {
        return pipe->left <= length ? length - pipe->left : 0;
    }
    return pipe->result == RESULT_STALLED ? USB_STALLED : USB_FAILED;
}

// is_control: others may run meanwhile, if usb.c allows that
static int wait_for(struct UsbPipe* pipe, uint32_t length, uint32_t most_ms, bool is_control) {
    struct UsbController* controller = pipe->device->controller;
    uint64_t start = timer_ms();

    while (pipe->is_waiting) {
        poll_locked(controller);
        if (!pipe->is_waiting) {
            break;
        }
        if (timer_ms() - start > most_ms || !is_alive(controller)) {
            xhci_clean(pipe);
            pipe->is_waiting = false;
            return USB_FAILED;
        }
        if (is_control) {
            usb_wait(0);
        } else {
            pause();
        }
    }
    return get_result(pipe, length);
}

int xhci_control(struct UsbDevice* device, struct UsbRequest request) {
    struct UsbPipe* pipe = &device->pipes[0];
    bool is_in = request.type & USB_IN;
    uint64_t setup;

    if (request.length > USB_CONTROL_SIZE || !is_alive(device->controller)) {
        return USB_FAILED;
    }
    memcpy(&setup, &request, sizeof(setup));

    bool were_enabled = lock();
    pipe->left = 0;
    pipe->is_waiting = true;
    add_part(pipe, setup, sizeof(setup), KIND(CONTROL_SETUP) | DATA_IS_INSIDE | (request.length == 0 ? 0 : is_in ? 3 : 2) << 16);
    if (request.length > 0) {
        add_part(pipe, (uint64_t) device->buffer, request.length, KIND(CONTROL_DATA) | TELL_IF_SHORT | (is_in ? DIRECTION_IN : 0));
    }
    pipe->last = add_part(pipe, 0, 0, KIND(CONTROL_STATUS) | TELL_AT_END | (is_in && request.length > 0 ? 0 : DIRECTION_IN));
    ring_doorbell(pipe);
    unlock(were_enabled);

    int result = wait_for(pipe, request.length, TIME_CONTROL, true);
    if (result < 0) {
        xhci_clean(pipe);
    }
    return result;
}

void xhci_listen(struct UsbPipe* pipe, void* data, uint32_t length) {
    pipe->left = 0;
    pipe->is_waiting = true;
    pipe->last = add_part(pipe, (uint64_t) data, length, KIND(DATA) | TELL_AT_END | TELL_IF_SHORT);
    ring_doorbell(pipe);
}

bool xhci_is_heard(const struct UsbPipe* pipe) {
    return !pipe->is_waiting;
}

int xhci_heard(const struct UsbPipe* pipe, uint32_t length) {
    return get_result(pipe, length);
}

int xhci_transfer(struct UsbPipe* pipe, void* data, uint32_t length, uint32_t most_ms) {
    if (!is_alive(pipe->device->controller)) {
        return USB_FAILED;
    }

    bool were_enabled = lock();
    xhci_listen(pipe, data, length);
    unlock(were_enabled);
    return wait_for(pipe, length, most_ms, false);
}

static volatile uint32_t* get_context(struct UsbDevice* device, volatile void* page, uint32_t number) {
    return (volatile uint32_t*) page + number * device->controller->context_words;
}

bool xhci_clean(struct UsbPipe* pipe) {
    struct UsbDevice* device = pipe->device;
    uint32_t state = get_context(device, device->used, pipe->number)[0] & 7;

    if (state == PIPE_IS_STUCK) {
        run_for_device(device, RESET_PIPE, pipe->number, 0);
    } else if (state == PIPE_IS_RUNNING) {
        run_for_device(device, STOP_PIPE, pipe->number, 0);
    }

    // forget everything that wasn't done
    return run_for_device(device, MOVE_PIPE, pipe->number, (uint64_t) (pipe->ring + pipe->next * PART_WORDS) | pipe->round);
}

// ---- Devices ----

// What we give the controller starts with which parts are in it.
static volatile uint32_t* start_change(struct UsbDevice* device, uint32_t parts) {
    volatile uint32_t* given = device->given;

    memset(device->given, 0, PAGE_SIZE);
    given[1] = parts;
    return given;
}

static volatile uint32_t* given_context(struct UsbDevice* device, uint32_t number) {
    return get_context(device, device->given, number + 1);
}

static void copy_slot(struct UsbDevice* device) {
    volatile uint32_t* from = get_context(device, device->used, 0);
    volatile uint32_t* to = given_context(device, 0);

    for (int i = 0; i < 3; i++) {
        to[i] = from[i];
    }
}

static void describe_pipe(struct UsbDevice* device, const struct UsbPipe* pipe, uint32_t type, uint32_t interval, uint32_t burst) {
    volatile uint32_t* context = given_context(device, pipe->number);
    bool is_periodic = (type & 3) == USB_INTERRUPT;

    context[0] = interval << 16;
    context[1] = 3u << 1 | type << 3 | burst << 8 | (uint32_t) pipe->packet_size << 16; // 3 tries
    context[2] = (uint32_t) (uint64_t) pipe->ring | pipe->round;
    context[3] = (uint64_t) pipe->ring >> 32;
    context[4] = (type == PIPE_CONTROL ? 8 : pipe->packet_size) | (is_periodic ? pipe->packet_size * (burst + 1) << 16 : 0);
}

static void free_device(struct UsbDevice* device) {
    for (int i = 0; i < USB_PIPES; i++) {
        free_page(device->pipes[i].ring);
        device->pipes[i].ring = NULL;
        device->pipes[i].number = 0;
    }
    free_page(device->given);
    free_page(device->used);
    free_page(device->buffer);
    device->given = NULL;
    device->used = NULL;
    device->buffer = NULL;
}

bool xhci_add(struct UsbDevice* device) {
    struct UsbController* controller = device->controller;
    struct UsbPipe* control = &device->pipes[0];

    device->slot = 0;
    device->given = get_page(controller);
    device->used = get_page(controller);
    device->buffer = get_page(controller);
    if (device->given == NULL || device->used == NULL || device->buffer == NULL || !make_ring(controller, control)
        || run_command(controller, 0, KIND(ENABLE_SLOT), &device->slot) != RESULT_GOOD) {
        free_device(device);
        return false;
    }
    control->device = device;
    control->number = 1;
    control->packet_size = device->speed >= USB_SUPER_SPEED ? 512 : device->speed == USB_HIGH_SPEED ? 64 : 8;

    start_change(device, 1 << 0 | 1 << 1);
    volatile uint32_t* slot = given_context(device, 0);
    slot[0] = device->route | (uint32_t) device->speed << 20 | 1u << 27;
    slot[1] = (uint32_t) device->root_port << 16;
    slot[2] = device->translator | (uint32_t) device->translator_port << 8;
    describe_pipe(device, control, PIPE_CONTROL, 0, 0);

    bool were_enabled = lock();
    controller->devices[device->slot] = (uint64_t) device->used;
    controller->slots[device->slot] = device;
    unlock(were_enabled);
    if (!run_for_device(device, ADDRESS_DEVICE, 0, (uint64_t) device->given)) {
        xhci_remove(device);
        return false;
    }
    usb_wait(10); // it may need some time to get used to its address
    return true;
}

void xhci_remove(struct UsbDevice* device) {
    struct UsbController* controller = device->controller;
    bool were_enabled = lock();

    controller->slots[device->slot] = NULL;
    unlock(were_enabled);

    // without an answer, the controller could still use the memory
    if (run_for_device(device, DISABLE_SLOT, 0, 0)) {
        controller->devices[device->slot] = 0;
        free_device(device);
    }
}

bool xhci_set_control_size(struct UsbDevice* device, uint16_t packet_size) {
    if (packet_size == device->pipes[0].packet_size) {
        return true;
    }
    device->pipes[0].packet_size = packet_size;
    start_change(device, 1 << 1);
    describe_pipe(device, &device->pipes[0], PIPE_CONTROL, 0, 0);
    return run_for_device(device, CHANGE_DEVICE, 0, (uint64_t) device->given);
}

bool xhci_set_hub(struct UsbDevice* device, uint8_t num_ports, uint8_t think_time) {
    volatile uint32_t* slot = given_context(device, 0);

    start_change(device, 1 << 0);
    copy_slot(device);
    slot[0] |= 1u << 26;
    slot[1] = (slot[1] & 0x00FFFFFF) | (uint32_t) num_ports << 24;
    if (device->speed == USB_HIGH_SPEED) {
        slot[2] |= (uint32_t) (think_time & 3) << 16;
    }
    return run_for_device(device, OPEN_PIPES, 0, (uint64_t) device->given);
}

// The controller wants a power of 2, in parts of 1/8 ms. Slow devices say it in ms.
static uint32_t get_interval(const struct UsbDevice* device, const struct UsbEndpoint* endpoint) {
    uint32_t interval = 3;

    if (endpoint->type != USB_INTERRUPT) {
        return 0;
    }
    if (device->speed >= USB_HIGH_SPEED) {
        return endpoint->interval >= 1 && endpoint->interval <= 16 ? endpoint->interval - 1 : 3;
    }
    while (interval < 10 && 2u << (interval - 3) <= endpoint->interval) {
        interval++;
    }
    return interval;
}

struct UsbPipe* xhci_open(struct UsbDevice* device, const struct UsbEndpoint* endpoint) {
    bool is_in = endpoint->address & USB_IN;
    uint32_t number = (endpoint->address & 15) * 2 + is_in;
    struct UsbPipe* pipe = NULL;

    for (int i = 1; i < USB_PIPES; i++) {
        if (device->pipes[i].number == number) {
            return NULL; // the device says something strange
        }
        if (device->pipes[i].number == 0 && pipe == NULL) {
            pipe = &device->pipes[i];
        }
    }
    if (number < 2 || pipe == NULL || endpoint->packet_size == 0 || endpoint->packet_size > 1024 || !make_ring(device->controller, pipe)) {
        return NULL;
    }
    pipe->device = device;
    pipe->address = endpoint->address;
    pipe->packet_size = endpoint->packet_size;
    pipe->is_waiting = false;
    pipe->number = number;

    start_change(device, 1u << 0 | 1u << number);
    copy_slot(device);
    volatile uint32_t* slot = given_context(device, 0);
    if (slot[0] >> 27 < number) {
        slot[0] = (slot[0] & 0x07FFFFFF) | number << 27; // the last one
    }
    describe_pipe(device, pipe, endpoint->type | (is_in ? 4 : 0), get_interval(device, endpoint), endpoint->burst);
    if (!run_for_device(device, OPEN_PIPES, 0, (uint64_t) device->given)) {
        pipe->number = 0;
        free_page(pipe->ring);
        pipe->ring = NULL;
        return NULL;
    }
    return pipe;
}

// ---- Ports ----

static volatile uint32_t* port_register(struct UsbController* controller, int port) {
    return &controller->registers[PORTS + (port - 1) * PORT_STEP];
}

// Most bits do something when a 1 is written, so leave those out.
static void set_port(struct UsbController* controller, int port, uint32_t bits) {
    volatile uint32_t* place = port_register(controller, port);

    *place = (*place & PORT_KEEP) | bits;
}

int xhci_num_ports(const struct UsbController* controller) {
    return controller->num_ports;
}

struct UsbPort* xhci_port(struct UsbController* controller, int port) {
    return &controller->ports[port];
}

bool xhci_is_connected(struct UsbController* controller, int port) {
    uint32_t state = *port_register(controller, port);

    return !controller->is_broken && state != 0xFFFFFFFF && (state & PORT_CONNECTED);
}

bool xhci_take_change(struct UsbController* controller, int port) {
    uint32_t state = *port_register(controller, port);

    if (state == 0xFFFFFFFF || !(state & PORT_CHANGES)) {
        return false;
    }
    set_port(controller, port, state & PORT_CHANGES); // writing them clears them
    return state & PORT_CONNECTION_CHANGED;
}

bool xhci_reset_port(struct UsbController* controller, int port, bool is_retry, enum UsbSpeed* speed) {
    volatile uint32_t* place = port_register(controller, port);
    uint64_t start = timer_ms();

    // with USB 3, a port gets ready by itself
    if (is_retry || !controller->is_usb_3[port] || !(*place & PORT_ENABLED)) {
        set_port(controller, port, controller->is_usb_3[port] ? PORT_FULL_RESET : PORT_RESET);
        do {
            usb_wait(10);
            if (timer_ms() - start > TIME_RESET || !(*place & PORT_CONNECTED)) {
                return false;
            }
        } while ((*place & PORT_RESET) || !(*place & PORT_ENABLED));
        usb_wait(20); // the device may rest after it
    }

    uint32_t state = *place;
    set_port(controller, port, state & PORT_CHANGES & ~PORT_CONNECTION_CHANGED);
    *speed = PORT_SPEED(state);
    return *speed >= USB_FULL_SPEED && (state & PORT_CONNECTED) && (state & PORT_ENABLED);
}

// ---- Finding them ----

static bool wait_until(volatile uint32_t* place, uint32_t bits, bool are_set) {
    uint64_t start = timer_ms();

    while (((*place & bits) != 0) != are_set) {
        if (timer_ms() - start > TIME_RESET) {
            return false;
        }
        pause();
    }
    return true;
}

// Without us, the BIOS uses it to make a USB keyboard look like an old one. Ask it to stop,
// and find out which ports are for USB 3.
static void read_extras(struct UsbController* controller) {
    uint32_t place = controller->abilities[ABILITIES] >> 16;

    for (int i = 0; i < 64 && place != 0 && place < XHCI_SIZE / 4 - 4; i++) {
        volatile uint32_t* extra = controller->abilities + place;
        uint32_t value = extra[0];

        if ((value & 0xFF) == EXTRA_OWNER) {
            extra[0] = value | OWNER_US;
            wait_until(extra, OWNER_BIOS, false);
            extra[0] = (extra[0] | OWNER_US) & ~OWNER_BIOS; // even if it doesn't answer
            extra[1] = (extra[1] & BIOS_KEEP) | BIOS_EVENTS;
        } else if ((value & 0xFF) == EXTRA_PORTS) {
            uint32_t first = extra[2] & 0xFF;
            uint32_t count = extra[2] >> 8 & 0xFF;

            for (uint32_t port = first; port < first + count && port <= MAX_PORTS; port++) {
                controller->is_usb_3[port] = value >> 24 == 3;
            }
        }
        if ((value >> 8 & 0xFF) == 0) {
            break;
        }
        place += value >> 8 & 0xFF;
    }
}

// Some controllers want memory for themselves.
static bool give_memory(struct UsbController* controller, uint32_t count) {
    uint64_t* list = get_page(controller);

    if (list == NULL || count > PAGE_SIZE / sizeof(*list)) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        list[i] = (uint64_t) get_page(controller);
        if (list[i] == 0) {
            return false;
        }
    }
    controller->devices[0] = (uint64_t) list;
    return true;
}

static bool start_controller(struct UsbController* controller) {
    volatile uint32_t* abilities = controller->abilities;
    uint32_t sizes_1 = abilities[SIZES_1];
    uint32_t sizes_2 = abilities[SIZES_2];
    uint32_t memory_pages = (sizes_2 >> 21 & 31) << 5 | sizes_2 >> 27;
    uint32_t num_slots = sizes_1 & 0xFF;

    controller->registers = abilities + (abilities[0] & 0xFF) / 4;
    controller->events_registers = abilities + (abilities[RUNTIME_AT] & ~31u) / 4 + EVENTS;
    controller->doorbells = abilities + (abilities[DOORBELLS_AT] & ~3u) / 4;
    controller->can_use_64_bits = abilities[ABILITIES] & CAN_USE_64_BITS;
    controller->context_words = abilities[ABILITIES] & HAS_BIG_CONTEXTS ? 16 : 8;
    controller->num_ports = sizes_1 >> 24 < MAX_PORTS ? sizes_1 >> 24 : MAX_PORTS;
    if ((abilities[RUNTIME_AT] | abilities[DOORBELLS_AT]) >= XHCI_SIZE * 16) {
        return false;
    }

    read_extras(controller);
    volatile uint32_t* registers = controller->registers;
    registers[COMMAND] &= ~COMMAND_RUN;
    if (!wait_until(&registers[STATUS], STATUS_STOPPED, true)) {
        return false;
    }
    registers[COMMAND] |= COMMAND_RESET;
    usb_wait(2); // some crash if they are asked something straight away
    if (!wait_until(&registers[COMMAND], COMMAND_RESET, false) || !wait_until(&registers[STATUS], STATUS_NOT_READY, false)
        || !(registers[PAGE_SIZES] & 1)) {
        return false;
    }

    controller->devices = get_page(controller);
    controller->events = get_page(controller);
    controller->event_round = 1;
    uint64_t* table = get_page(controller);
    if (controller->devices == NULL || controller->events == NULL || table == NULL || !make_ring(controller, &controller->commands)
        || (memory_pages > 0 && !give_memory(controller, memory_pages))) {
        return false;
    }

    registers[CONFIG] = num_slots < MAX_SLOTS ? num_slots : MAX_SLOTS;
    write_address(registers + DEVICE_LIST, (uint64_t) controller->devices);
    write_address(registers + COMMAND_RING, (uint64_t) controller->commands.ring | 1);
    table[0] = (uint64_t) controller->events;
    table[1] = PARTS;
    controller->events_registers[EVENTS_CONTROL] = 1; // no interrupts, and forget an old one
    controller->events_registers[EVENTS_SIZE] = 1;
    write_address(controller->events_registers + EVENTS_DONE, (uint64_t) controller->events | EVENTS_ARE_HANDLED);
    write_address(controller->events_registers + EVENTS_TABLE, (uint64_t) table);
    barrier();
    registers[COMMAND] |= COMMAND_RUN;
    if (!wait_until(&registers[STATUS], STATUS_STOPPED, false)) {
        return false;
    }

    for (int port = 1; port <= controller->num_ports; port++) {
        if (!(*port_register(controller, port) & PORT_POWER)) {
            set_port(controller, port, PORT_POWER);
        }
    }
    return true;
}

int xhci_start() {
    struct PciDevice device;
    uint32_t position = 0;

    while (num_controllers < MAX_CONTROLLERS && pci_next(&position, &device)) {
        if (device.class_code != CLASS_BUS || device.subclass != SUBCLASS_USB || device.interface != INTERFACE_XHCI) {
            continue;
        }

        struct UsbController* controller = &controllers[num_controllers];
        uint64_t address = pci_memory_address(&device, 0);
        if (address == 0 || !paging_add_device(address, XHCI_SIZE)) {
            continue;
        }
        pci_enable(&device);
        memset(controller, 0, sizeof(*controller));
        controller->abilities = (volatile uint32_t*) address;
        if (start_controller(controller)) {
            num_controllers++;
        } else if (controller->registers != NULL) {
            controller->registers[COMMAND] &= ~COMMAND_RUN; // it keeps the memory, to be safe
        }
    }
    return num_controllers;
}

struct UsbController* xhci_get(int number) {
    return &controllers[number];
}
