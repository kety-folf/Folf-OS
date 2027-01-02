#include "string.h"
#include "timer.h"
#include "usb_controller_kinds.h"

#include <stddef.h>

// The controller for USB 2 in PCs from about 2002 to 2012. Each pipe has a head in memory
// with a list of what to do. The controller goes around all heads, and writes what happened
// into the lists.
//
// It can only talk to fast devices. Slow ones work behind a hub, which translates. Without
// one, they belong to an older controller next to this one, and we give them to it. We have
// no driver for that, but the BIOS often uses it to make a keyboard look like an old one.

#define INTERFACE_EHCI 0x20
#define EHCI_SIZE 0x1000
#define MAX_CONTROLLERS 4
#define MAX_ADDRESSES 128

// ---- Registers, in 4 bytes ----

#define SIZES (0x04 / 4)
#define ABILITIES (0x08 / 4)
#define CAN_USE_64_BITS (1u << 0)

// These are after the ones above
#define COMMAND (0x00 / 4)
#define STATUS (0x04 / 4)
#define INTERRUPTS (0x08 / 4)
#define FRAME (0x0C / 4)
#define UPPER_ADDRESS (0x10 / 4)
#define FRAME_LIST (0x14 / 4)
#define HEADS_LIST (0x18 / 4)
#define ALL_PORTS (0x40 / 4)
#define PORTS (0x44 / 4)

#define COMMAND_RUN (1u << 0)
#define COMMAND_RESET (1u << 1)
#define COMMAND_FRAMES (1u << 4)
#define COMMAND_HEADS (1u << 5)
#define COMMAND_TELL (1u << 6) // when nothing that was taken out is used any more
#define COMMAND_RARELY (8u << 16) // interrupts, which we don't use
#define STATUS_BROKEN (1u << 4)
#define STATUS_TOLD (1u << 5) // the answer to COMMAND_TELL. Writing it clears it.
#define STATUS_STOPPED (1u << 12)

#define PORT_CONNECTED (1u << 0)
#define PORT_CONNECTION_CHANGED (1u << 1)
#define PORT_ENABLED (1u << 2)
#define PORT_CHANGES (1u << 1 | 1u << 3 | 1u << 5)
#define PORT_RESET (1u << 8)
#define PORT_LINES(value) ((value) >> 10 & 3)
#define LINES_SLOW 1
#define PORT_POWER (1u << 12)
#define PORT_GIVEN_AWAY (1u << 13)
#define PORT_KEEP (PORT_ENABLED | PORT_POWER | PORT_GIVEN_AWAY)

// In the settings of the PCI device
#define EXTRA_OWNER 1
#define OWNER_BIOS (1u << 16)
#define OWNER_US (1u << 24)
#define BIOS_EVENTS (7u << 29)

// ---- Heads ----

// Each pipe has a page. It starts with its head, in 4 bytes:
#define HEAD_LINK 0
#define HEAD_DEVICE 1
#define HEAD_HUB 2
#define HEAD_NEXT 4 // from here, it is like a part of the list
#define HEAD_OTHER 5
#define HEAD_STATE 6

#define LINK_END 1u
#define LINK_HEAD 2u

#define DEVICE_SPEED(speed) ((uint32_t) (speed) << 12) // 0 full, 1 low, 2 high
#define DEVICE_SETS_TOGGLE (1u << 14)
#define DEVICE_IS_START (1u << 15)
#define DEVICE_SLOW_CONTROL (1u << 27)
#define DEVICE_PATIENCE (4u << 28)
#define HUB_ONE_PACKET (1u << 30)
#define HUB_START_AT 0x01u // the parts of a ms in which the controller asks a device
#define HUB_ASK_AGAIN_AT 0x1C00u // and for slow ones, when it asks the hub for the answer

// ---- Lists ----

#define SETUP_AT 96 // the 8 bytes of a question
#define PARTS_AT 128
#define PART_STEP 64
#define PARTS 62

#define PART_NEXT 0
#define PART_OTHER 1 // next if there was less data
#define PART_STATE 2
#define PART_DATA 3 // 5 addresses, and then their upper halves
#define PART_DATA_UPPER 8
#define PART_PAGES 5
#define PAGE 4096u

#define STATE_ACTIVE (1u << 7)
#define STATE_STOPPED (1u << 6)
#define STATE_BAD (1u << 5 | 1u << 4) // a problem that is no answer
#define STATE_TRIES(value) ((value) >> 10 & 3)
#define STATE_3_TRIES (3u << 10)
#define STATE_OUT (0u << 8)
#define STATE_IN (1u << 8)
#define STATE_SETUP (2u << 8)
#define STATE_LENGTH(value) ((value) >> 16 & 0x7FFF)
#define STATE_TOGGLE (1u << 31)

// Devices that say something when they want to are asked every 8 ms.
#define FRAMES 1024
#define PHASES 8

#define TIME_RESET 50 // ms
#define TIME_TAKEN_OUT 100

struct Ehci {
    struct UsbController base; // must be first
    volatile uint32_t* registers;
    bool can_use_64_bits;
    volatile uint32_t* start; // a head that is always there, so the circle is never empty
    volatile uint32_t* frames;
    struct UsbDevice* devices[MAX_ADDRESSES];
};

static struct Ehci controllers[MAX_CONTROLLERS];
static int num_controllers = 0;

static void barrier() {
    __asm__ volatile ("" : : : "memory");
}

static struct Ehci* ehci_of(const struct UsbDevice* device) {
    return (struct Ehci*) device->controller;
}

static uint32_t link_to(const volatile uint32_t* head) {
    return (uint32_t) (uint64_t) head | LINK_HEAD;
}

static volatile uint32_t* follow(uint32_t link) {
    return (volatile uint32_t*) (uint64_t) (link & ~31u);
}

static void wait_ms(uint32_t ms) {
    uint64_t start = timer_ms();

    while (timer_ms() - start <= ms) {
        __asm__ volatile ("pause");
    }
}

static bool is_alive(struct UsbController* base) {
    uint32_t status = ((struct Ehci*) base)->registers[STATUS];

    // all bits are set if it isn't there any more
    if (status == 0xFFFFFFFF || (status & STATUS_BROKEN)) {
        base->is_broken = true;
    }
    return !base->is_broken;
}

// ---- Which pipes it goes around ----

static bool is_periodic(const struct UsbPipe* pipe) {
    return pipe->type == USB_INTERRUPT;
}

static void set_frames(struct Ehci* controller, int phase, uint32_t link) {
    for (int i = phase; i < FRAMES; i += PHASES) {
        controller->frames[i] = link;
    }
}

static void put_in(struct UsbPipe* pipe) {
    struct Ehci* controller = ehci_of(pipe->device);
    bool were_enabled = usb_lock();

    if (is_periodic(pipe)) {
        pipe->ring[HEAD_LINK] = controller->frames[pipe->phase];
        barrier();
        set_frames(controller, pipe->phase, link_to(pipe->ring));
    } else {
        pipe->ring[HEAD_LINK] = controller->start[HEAD_LINK];
        barrier();
        controller->start[HEAD_LINK] = link_to(pipe->ring);
    }
    usb_unlock(were_enabled);
}

// Take a pipe out, and wait until the controller has forgotten it. False if that isn't sure.
static bool take_out(struct UsbPipe* pipe) {
    struct Ehci* controller = ehci_of(pipe->device);
    uint32_t link = link_to(pipe->ring);
    bool were_enabled = usb_lock();

    if (is_periodic(pipe) && controller->frames[pipe->phase] == link) {
        set_frames(controller, pipe->phase, pipe->ring[HEAD_LINK]);
    } else {
        volatile uint32_t* head = is_periodic(pipe) ? follow(controller->frames[pipe->phase]) : controller->start;

        while (head[HEAD_LINK] != link) {
            head = follow(head[HEAD_LINK]);
        }
        head[HEAD_LINK] = pipe->ring[HEAD_LINK];
    }
    usb_unlock(were_enabled);

    if (!is_alive(&controller->base)) {
        return false;
    }
    if (is_periodic(pipe)) {
        wait_ms(2);
        return true;
    }

    volatile uint32_t* registers = controller->registers;
    uint64_t start = timer_ms();
    registers[COMMAND] |= COMMAND_TELL;
    while (registers[COMMAND] & COMMAND_TELL) { // it clears this itself
        if (timer_ms() - start > TIME_TAKEN_OUT) {
            controller->base.is_broken = true; // it should always answer
            return false;
        }
    }
    registers[STATUS] = STATUS_TOLD; // some controllers do nothing else until we have seen it
    return true;
}

// ---- Transfers ----

static volatile uint32_t* get_part(const struct UsbPipe* pipe, uint32_t number) {
    return pipe->ring + (PARTS_AT + number * PART_STEP) / 4;
}

static uint32_t after(uint32_t number) {
    return (number + 1) % PARTS;
}

static uint32_t address_of(volatile void* place) {
    return (uint32_t) (uint64_t) place;
}

// The last part in a list is always an empty one that isn't active. Fill it, and add a new
// empty one. Returns what its state must be to begin.
static uint32_t fill_part(struct UsbPipe* pipe, uint64_t data, uint32_t length, uint32_t state) {
    volatile uint32_t* part = get_part(pipe, pipe->next);
    volatile uint32_t* empty = get_part(pipe, after(pipe->next));

    empty[PART_NEXT] = LINK_END;
    empty[PART_OTHER] = LINK_END;
    empty[PART_STATE] = 0;
    part[PART_NEXT] = address_of(empty);
    part[PART_OTHER] = LINK_END;
    for (uint32_t i = 0; i < PART_PAGES; i++) {
        uint64_t address = i == 0 ? data : (data & ~(uint64_t) (PAGE - 1)) + i * PAGE;

        part[PART_DATA + i] = address;
        part[PART_DATA_UPPER + i] = address >> 32;
    }
    pipe->next = after(pipe->next);
    return state | length << 16 | STATE_3_TRIES | STATE_ACTIVE;
}

static void ask(struct UsbDevice* device, struct UsbRequest request) {
    struct UsbPipe* pipe = &device->pipes[0];
    bool is_in = request.type & USB_IN;
    void* setup = (uint8_t*) pipe->ring + SETUP_AT;

    memcpy(setup, &request, sizeof(request));
    pipe->first = pipe->next;
    uint32_t first_state = fill_part(pipe, (uint64_t) setup, sizeof(request), STATE_SETUP);
    if (request.length > 0) {
        uint32_t number = pipe->next;
        uint32_t state = fill_part(pipe, (uint64_t) device->buffer, request.length, STATE_TOGGLE | (is_in ? STATE_IN : STATE_OUT));

        get_part(pipe, number)[PART_STATE] = state;
    }
    uint32_t number = pipe->next;
    uint32_t state = fill_part(pipe, 0, 0, STATE_TOGGLE | (is_in && request.length > 0 ? STATE_OUT : STATE_IN));
    get_part(pipe, number)[PART_STATE] = state;

    // the controller may begin with the first part as soon as it is active
    barrier();
    get_part(pipe, pipe->first)[PART_STATE] = first_state;
}

static void move(struct UsbPipe* pipe, void* data, uint32_t length) {
    uint32_t direction = pipe->address & USB_IN ? STATE_IN : STATE_OUT;
    uint64_t address = (uint64_t) data;
    uint32_t first_state = 0;

    pipe->first = pipe->next;
    do {
        uint32_t most = PART_PAGES * PAGE - address % PAGE;
        uint32_t size = length <= most ? length : most - most % pipe->packet_size;
        uint32_t number = pipe->next;
        uint32_t state = fill_part(pipe, address, size, direction);

        if (number == pipe->first) {
            first_state = state;
        } else {
            get_part(pipe, number)[PART_STATE] = state;
        }
        address += size;
        length -= size;
    } while (length > 0);

    // with less data than that, leave out the rest
    for (uint32_t i = pipe->first; i != pipe->next; i = after(i)) {
        get_part(pipe, i)[PART_OTHER] = address_of(get_part(pipe, pipe->next));
    }
    barrier();
    get_part(pipe, pipe->first)[PART_STATE] = first_state;
}

static void look_at_pipe(struct UsbPipe* pipe) {
    bool is_control = pipe->number == 1;
    uint32_t left = 0;

    for (uint32_t i = pipe->first; i != pipe->next; i = after(i)) {
        uint32_t state = get_part(pipe, i)[PART_STATE];

        if (state & STATE_ACTIVE) {
            return;
        }
        left += STATE_LENGTH(state);
        if (state & STATE_STOPPED) {
            usb_pipe_done(pipe, !(state & STATE_BAD) && STATE_TRIES(state) > 0 ? USB_STALLED : USB_FAILED);
            return;
        }
        if (!is_control && STATE_LENGTH(state) > 0) {
            // the others are left out, and still say how much they wanted
            for (i = after(i); i != pipe->next; i = after(i)) {
                left += STATE_LENGTH(get_part(pipe, i)[PART_STATE]);
            }
            break;
        }
    }
    pipe->left = left;
    usb_pipe_done(pipe, 0);
}

static void poll(struct UsbController* base) {
    struct Ehci* controller = (struct Ehci*) base;

    for (int i = 0; i < MAX_ADDRESSES && !base->is_broken; i++) {
        struct UsbDevice* device = controller->devices[i];

        for (int j = 0; j < USB_PIPES && device != NULL; j++) {
            if (device->pipes[j].number != 0 && device->pipes[j].is_waiting) {
                look_at_pipe(&device->pipes[j]);
            }
        }
    }
}

// ---- Pipes ----

// Only while the controller doesn't use it. Forgets everything that wasn't done.
static void describe(struct UsbPipe* pipe) {
    const struct UsbDevice* device = pipe->device;
    bool is_fast = device->speed == USB_HIGH_SPEED;
    bool is_control = pipe->number == 1;
    volatile uint32_t* head = pipe->ring;
    volatile uint32_t* empty = get_part(pipe, pipe->next);

    empty[PART_NEXT] = LINK_END;
    empty[PART_OTHER] = LINK_END;
    empty[PART_STATE] = 0;

    head[HEAD_DEVICE] = device->slot | (uint32_t) (pipe->address & 15) << 8 | DEVICE_SPEED(is_fast ? 2 : device->speed == USB_LOW_SPEED)
        | (is_control ? DEVICE_SETS_TOGGLE : 0) | (is_control && !is_fast ? DEVICE_SLOW_CONTROL : 0)
        | (uint32_t) pipe->packet_size << 16 | (is_fast && !is_periodic(pipe) ? DEVICE_PATIENCE : 0);
    head[HEAD_HUB] = HUB_ONE_PACKET | (is_periodic(pipe) ? HUB_START_AT : 0);
    if (!is_fast) {
        head[HEAD_HUB] |= (uint32_t) device->translator << 16 | (uint32_t) device->translator_port << 23 | (is_periodic(pipe) ? HUB_ASK_AGAIN_AT : 0);
    }
    head[HEAD_NEXT] = address_of(empty);
    head[HEAD_OTHER] = LINK_END;
    barrier();
    head[HEAD_STATE] = 0;
}

static bool clean(struct UsbPipe* pipe) {
    bool is_forgotten = take_out(pipe);

    if (is_forgotten) {
        describe(pipe);
    }
    put_in(pipe); // also if it is broken, because remove() looks for it there
    return is_forgotten;
}

static bool open(struct UsbPipe* pipe, const struct UsbEndpoint* endpoint) {
    struct Ehci* controller = ehci_of(pipe->device);

    pipe->ring = usb_get_page(false);
    if (pipe->ring == NULL) {
        return false;
    }
    pipe->type = endpoint->type;
    pipe->next = 0;
    pipe->first = 0;
    pipe->phase = 0;
    while (is_periodic(pipe) && pipe->phase < PHASES - 1 && controller->frames[pipe->phase] != LINK_END) {
        pipe->phase++;
    }
    describe(pipe);
    put_in(pipe);
    return true;
}

// ---- Devices ----

static void remove(struct UsbDevice* device) {
    struct Ehci* controller = ehci_of(device);
    bool were_enabled = usb_lock();
    bool is_forgotten = true;

    controller->devices[device->slot] = NULL;
    usb_unlock(were_enabled);

    for (int i = 0; i < USB_PIPES; i++) {
        struct UsbPipe* pipe = &device->pipes[i];

        if (pipe->number == 0) {
            continue;
        }
        if (take_out(pipe)) {
            usb_free_page(pipe->ring);
        } else {
            is_forgotten = false; // it could still use the memory
        }
        pipe->ring = NULL;
        pipe->number = 0;
    }
    if (is_forgotten) {
        usb_free_page(device->buffer);
    }
    device->buffer = NULL;
}

static bool set_control_size(struct UsbDevice* device, uint16_t packet_size) {
    device->pipes[0].packet_size = packet_size;
    return clean(&device->pipes[0]);
}

static bool add(struct UsbDevice* device) {
    static const struct UsbEndpoint control_endpoint = { .address = 0, .type = 0 };
    struct Ehci* controller = ehci_of(device);
    struct UsbPipe* control = &device->pipes[0];
    uint8_t address = 1;

    while (address < MAX_ADDRESSES && controller->devices[address] != NULL) {
        address++;
    }
    device->buffer = address < MAX_ADDRESSES ? usb_get_page(false) : NULL;
    if (device->buffer == NULL) {
        return false;
    }

    // it listens to address 0 until it gets its own
    device->slot = 0;
    control->device = device;
    control->packet_size = device->speed == USB_HIGH_SPEED ? 64 : 8;
    control->number = 1;
    if (!open(control, &control_endpoint)) {
        control->number = 0;
        usb_free_page(device->buffer);
        device->buffer = NULL;
        return false;
    }

    bool were_enabled = usb_lock();
    controller->devices[0] = device;
    usb_unlock(were_enabled);
    bool is_fine = controller_control(device, (struct UsbRequest) { .request = 5, .value = address }) >= 0;
    usb_wait(10); // it may need some time to get used to it

    were_enabled = usb_lock();
    controller->devices[0] = NULL;
    controller->devices[address] = device;
    device->slot = address;
    usb_unlock(were_enabled);
    if (!is_fine || !clean(control)) {
        remove(device);
        return false;
    }
    return true;
}

static bool set_hub(struct UsbDevice* device, uint8_t num_ports, uint8_t think_time) {
    (void) device;
    (void) num_ports;
    (void) think_time;
    return true; // what is behind it says where it is
}

// ---- Ports ----

static volatile uint32_t* port_register(struct UsbController* base, int port) {
    return &((struct Ehci*) base)->registers[PORTS + port - 1];
}

// Writing a 1 to a change clears it, so leave those out.
static void set_port(struct UsbController* base, int port, uint32_t bits, uint32_t without) {
    volatile uint32_t* place = port_register(base, port);

    *place = (*place & PORT_KEEP & ~without) | bits;
    wait_ms(1); // it can take a moment until it shows
}

static bool is_connected(struct UsbController* base, int port) {
    uint32_t state = *port_register(base, port);

    return !base->is_broken && state != 0xFFFFFFFF && (state & PORT_CONNECTED) && !(state & PORT_GIVEN_AWAY);
}

static bool take_change(struct UsbController* base, int port) {
    uint32_t state = *port_register(base, port);

    if (state == 0xFFFFFFFF || !(state & PORT_CHANGES)) {
        return false;
    }
    set_port(base, port, state & PORT_CHANGES, 0);
    return state & PORT_CONNECTION_CHANGED;
}

static bool reset_port(struct UsbController* base, int port, bool is_retry, enum UsbSpeed* speed) {
    volatile uint32_t* place = port_register(base, port);

    (void) is_retry;
    if ((*place & PORT_ENABLED) || PORT_LINES(*place) != LINES_SLOW) {
        set_port(base, port, PORT_RESET, PORT_ENABLED);
        usb_wait(TIME_RESET);
        set_port(base, port, 0, PORT_ENABLED);
        if (!usb_wait_until(place, PORT_RESET, false)) {
            return false;
        }
        usb_wait(20); // the device may rest after it
        if (*place & PORT_ENABLED) {
            *speed = USB_HIGH_SPEED;
            return *place & PORT_CONNECTED;
        }
    }
    if (*place & PORT_CONNECTED) {
        set_port(base, port, PORT_GIVEN_AWAY, 0); // it comes back when the device is pulled out
    }
    return false;
}

// ---- Starting ----

// The BIOS may use it for a keyboard. Ask it to stop.
static void take_from_bios(const struct PciDevice* device, uint32_t place) {
    for (int i = 0; i < 16 && place >= 0x40; i++) {
        uint32_t value = pci_read(device, place);

        if ((value & 0xFF) == EXTRA_OWNER) {
            uint64_t start = timer_ms();

            pci_write(device, place, value | OWNER_US);
            while ((pci_read(device, place) & OWNER_BIOS) && timer_ms() - start < 1000) {
                __asm__ volatile ("pause");
            }
            pci_write(device, place, (pci_read(device, place) | OWNER_US) & ~OWNER_BIOS); // even if it doesn't answer
            pci_write(device, place + 4, BIOS_EVENTS);
        }
        place = value >> 8 & 0xFC;
    }
}

static bool start_controller(struct Ehci* controller, const struct PciDevice* device, volatile uint32_t* abilities) {
    volatile uint32_t* registers = abilities + (abilities[0] & 0xFF) / 4;
    int num_ports = abilities[SIZES] & 15;

    controller->registers = registers;
    controller->can_use_64_bits = abilities[ABILITIES] & CAN_USE_64_BITS;
    controller->base.num_ports = num_ports;
    take_from_bios(device, abilities[ABILITIES] >> 8 & 0xFC);

    registers[COMMAND] &= ~(COMMAND_RUN | COMMAND_TELL);
    if (!usb_wait_until(&registers[STATUS], STATUS_STOPPED, true)) {
        return false;
    }
    // If the BIOS has sorted the ports already, leave them like that. The older controller
    // may have the keyboard, and the BIOS can lose it if that changes.
    if (!(registers[ALL_PORTS] & 1)) {
        registers[COMMAND] |= COMMAND_RESET;
        if (!usb_wait_until(&registers[COMMAND], COMMAND_RESET, false)) {
            return false;
        }
    }

    controller->start = usb_get_page(false);
    controller->frames = usb_get_page(false);
    if (controller->start == NULL || controller->frames == NULL) {
        return false;
    }
    controller->start[HEAD_LINK] = link_to(controller->start);
    controller->start[HEAD_DEVICE] = DEVICE_IS_START | DEVICE_SPEED(2) | 64u << 16;
    controller->start[HEAD_HUB] = HUB_ONE_PACKET;
    controller->start[HEAD_NEXT] = LINK_END;
    controller->start[HEAD_OTHER] = LINK_END;
    controller->start[HEAD_STATE] = STATE_STOPPED; // it never does anything
    for (int i = 0; i < FRAMES; i++) {
        controller->frames[i] = LINK_END;
    }

    registers[INTERRUPTS] = 0;
    if (controller->can_use_64_bits) {
        registers[UPPER_ADDRESS] = 0;
    }
    registers[FRAME] = 0;
    registers[FRAME_LIST] = address_of(controller->frames);
    registers[HEADS_LIST] = address_of(controller->start);
    barrier();
    registers[COMMAND] = COMMAND_RUN | COMMAND_FRAMES | COMMAND_HEADS | COMMAND_RARELY;
    if (!usb_wait_until(&registers[STATUS], STATUS_STOPPED, false)) {
        return false;
    }

    registers[ALL_PORTS] = 1;
    wait_ms(5);
    for (int port = 1; port <= num_ports; port++) {
        if (!(*port_register(&controller->base, port) & PORT_POWER)) {
            set_port(&controller->base, port, PORT_POWER, 0);
        }
    }
    return true;
}

static struct UsbController* start(const struct PciDevice* device, uint64_t address) {
    struct Ehci* controller = &controllers[num_controllers];

    if (num_controllers == MAX_CONTROLLERS) {
        return NULL;
    }
    memset(controller, 0, sizeof(*controller));
    if (!start_controller(controller, device, (volatile uint32_t*) address)) {
        controller->registers[COMMAND] &= ~COMMAND_RUN; // it keeps the memory, to be safe
        return NULL;
    }
    num_controllers++;
    return &controller->base;
}

const struct UsbControllerKind ehci_kind = {
    .interface = INTERFACE_EHCI, .memory_size = EHCI_SIZE, .start = start, .is_alive = is_alive, .poll = poll,
    .is_connected = is_connected, .take_change = take_change, .reset_port = reset_port,
    .add = add, .remove = remove, .set_control_size = set_control_size, .set_hub = set_hub, .open = open, .clean = clean,
    .ask = ask, .move = move,
};
