#include "ahci.h"
#include "disk_info.h"
#include "pages.h"
#include "paging.h"
#include "pci.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// SATA disks. A controller (AHCI) has up to 32 ports, with one disk each. We write a
// command in memory, and the controller reads it and copies the data by itself.

#define CLASS_DISK 0x01
#define SUBCLASS_SATA 0x06
#define INTERFACE_AHCI 0x01
#define AHCI_BAR 5
#define AHCI_SIZE 0x1100
#define MAX_PORTS 32

struct Port {
    uint32_t list_low; // where our commands are
    uint32_t list_high;
    uint32_t answers_low; // where the disk's answers go
    uint32_t answers_high;
    uint32_t interrupts;
    uint32_t interrupts_on;
    uint32_t control;
    uint32_t reserved1;
    uint32_t disk_status; // in the lowest byte, as IDE disks have it
    uint32_t kind;
    uint32_t link;
    uint32_t link_control;
    uint32_t link_errors;
    uint32_t queued;
    uint32_t commands; // a bit for each one that isn't done yet
    uint32_t reserved2[17];
};

struct Controller {
    uint32_t abilities;
    uint32_t control;
    uint32_t interrupts;
    uint32_t ports; // a bit for each one that exists
    uint32_t reserved1[5];
    uint32_t more_abilities;
    uint32_t owner;
    uint32_t reserved2[53];
    struct Port port[MAX_PORTS];
};

#define CONTROL_AHCI (1u << 31)
#define CONTROL_INTERRUPTS (1u << 1)
#define ABLE_OWNER (1u << 0)
#define OWNER_BIOS (1u << 0)
#define OWNER_WE (1u << 1)
#define OWNER_BIOS_BUSY (1u << 4)

#define PORT_START (1u << 0)
#define PORT_SPIN_UP (1u << 1)
#define PORT_POWER (1u << 2)
#define PORT_ANSWERS (1u << 4)
#define PORT_ANSWERS_RUNNING (1u << 14)
#define PORT_RUNNING (1u << 15)
#define PORT_ACTIVE (1u << 28)
#define PORT_STATE_MASK (15u << 28)
#define INTERRUPT_ERRORS 0x7D800010u // everything that means that a command failed
#define LINK_STATE 15
#define LINK_NOTHING 0
#define LINK_READY 3
#define LINK_RESET 1
#define KIND_DISK 0x00000101

#define STATUS_ERROR 0x01
#define STATUS_DATA 0x08
#define STATUS_FAULT 0x20
#define STATUS_BUSY 0x80

#define COMMAND_IDENTIFY 0xEC
#define COMMAND_READ 0x25
#define COMMAND_WRITE 0x35
#define COMMAND_FLUSH 0xEA

// Times in ms
#define TIME_LINK 200 // for a disk to be noticed
#define TIME_CONTROLLER 600
#define TIME_COMMAND 15000 // a sleeping disk first has to start spinning

// What the controller reads
struct CommandEntry {
    uint16_t flags;
    uint16_t num_parts;
    uint32_t done; // in bytes
    uint64_t table;
    uint32_t reserved[4];
};

struct CommandTable {
    uint8_t command[64];
    uint8_t cd_command[16];
    uint8_t reserved1[48];
    uint64_t address;
    uint32_t reserved2;
    uint32_t last_byte; // the size - 1
};

#define FLAGS_SIZE 5 // of the command, in steps of 4 bytes
#define FLAG_WRITE (1 << 6)

// One page for each disk. We only give it one command at a time.
struct PortMemory {
    volatile struct CommandEntry list[32]; // 1 KB
    volatile uint8_t answers[256];
    volatile struct CommandTable table; // must start at a multiple of 128
};

struct Disk {
    volatile struct Port* port;
    struct PortMemory* memory;
};

static struct Disk found[MAX_PORTS];
static int num_found = 0;

// The controller can't use the memory of programs, so everything goes through here.
static uint8_t buffer[BLOCK_MOST_SECTORS * SECTOR_SIZE] __attribute__((aligned(4096)));

static void barrier() {
    __asm__ volatile ("" : : : "memory");
}

// Wait until these bits are all 0, or not.
static bool wait_for(volatile uint32_t* value, uint32_t bits, uint32_t wanted, uint32_t ms) {
    uint64_t start = timer_ms();

    while ((*value & bits) != wanted) {
        if (timer_ms() - start > ms) {
            return false;
        }
        __asm__ volatile ("pause");
    }
    return true;
}

static bool stop_port(volatile struct Port* port) {
    port->control &= ~PORT_START;
    if (!wait_for(&port->control, PORT_RUNNING, 0, TIME_CONTROLLER)) {
        return false;
    }
    port->control &= ~PORT_ANSWERS;
    return wait_for(&port->control, PORT_ANSWERS_RUNNING, 0, TIME_CONTROLLER);
}

static void clear_errors(volatile struct Port* port) {
    port->link_errors = 0xFFFFFFFF;
    port->interrupts = 0xFFFFFFFF;
}

// After an error, the port does nothing until it is started again.
static void restart_port(volatile struct Port* port) {
    port->control &= ~PORT_START;
    wait_for(&port->control, PORT_RUNNING, 0, TIME_CONTROLLER);

    if (port->disk_status & (STATUS_BUSY | STATUS_DATA)) {
        // the disk hangs, so reset it
        port->link_control = (port->link_control & ~(uint32_t) LINK_STATE) | LINK_RESET;
        uint64_t start = timer_ms();
        while (timer_ms() - start < 3) {
            __asm__ volatile ("pause");
        }
        port->link_control &= ~(uint32_t) LINK_STATE;
        wait_for(&port->link, LINK_STATE, LINK_READY, TIME_CONTROLLER);
        port->link_errors = 0xFFFFFFFF;
        wait_for(&port->disk_status, STATUS_BUSY | STATUS_DATA, 0, TIME_COMMAND);
    }
    clear_errors(port);
    port->control |= PORT_START;
}

static bool run_command(struct Disk* disk, uint8_t command, uint64_t sector, uint32_t count, uint32_t size, bool is_write) {
    volatile struct Port* port = disk->port;
    volatile struct CommandEntry* entry = &disk->memory->list[0];
    volatile struct CommandTable* table = &disk->memory->table;

    if (!wait_for(&port->disk_status, STATUS_BUSY | STATUS_DATA, 0, TIME_COMMAND)) {
        restart_port(port);
        return false;
    }

    memset((void*) table, 0, sizeof(*table));
    table->command[0] = 0x27; // from us to the disk
    table->command[1] = 0x80; // it is a command
    table->command[2] = command;
    table->command[4] = sector;
    table->command[5] = sector >> 8;
    table->command[6] = sector >> 16;
    table->command[7] = command == COMMAND_IDENTIFY ? 0 : 0x40; // count in sectors
    table->command[8] = sector >> 24;
    table->command[9] = sector >> 32;
    table->command[10] = sector >> 40;
    table->command[12] = count;
    table->command[13] = count >> 8;
    table->address = (uint64_t) buffer;
    table->last_byte = size - 1;

    entry->flags = FLAGS_SIZE | (is_write ? FLAG_WRITE : 0);
    entry->num_parts = size > 0 ? 1 : 0;
    entry->done = 0;
    entry->table = (uint64_t) table;

    clear_errors(port);
    barrier();
    port->commands = 1;

    uint64_t start = timer_ms();
    bool is_good = true;
    while (is_good && (port->commands & 1)) {
        is_good = !(port->interrupts & INTERRUPT_ERRORS) && timer_ms() - start <= TIME_COMMAND;
        __asm__ volatile ("pause");
    }
    barrier();
    if (!is_good || (port->interrupts & INTERRUPT_ERRORS) || (port->disk_status & (STATUS_ERROR | STATUS_FAULT))) {
        restart_port(port);
        return false;
    }
    return is_write || entry->done == size;
}

static bool is_on_disk(const struct BlockDevice* device, uint64_t sector, uint32_t count) {
    return count > 0 && count <= BLOCK_MOST_SECTORS && sector < device->num_sectors && count <= device->num_sectors - sector;
}

static bool ahci_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    if (!is_on_disk(device, sector, count)
        || !run_command(&found[device->id], COMMAND_READ, sector, count, count * SECTOR_SIZE, false)) {
        return false;
    }
    memcpy(data, buffer, count * SECTOR_SIZE);
    return true;
}

static bool ahci_read(struct BlockDevice* device, uint64_t sector, void* data) {
    return ahci_read_many(device, sector, 1, data);
}

static bool ahci_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    if (!is_on_disk(device, sector, count)) {
        return false;
    }
    memcpy(buffer, data, count * SECTOR_SIZE);
    return run_command(&found[device->id], COMMAND_WRITE, sector, count, count * SECTOR_SIZE, true);
}

static bool ahci_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    return ahci_write_many(device, sector, 1, data);
}

static bool ahci_flush(struct BlockDevice* device) {
    return run_command(&found[device->id], COMMAND_FLUSH, 0, 0, 0, false);
}

// ---- Finding them ----

// The BIOS may still use the controller, and has to stop first.
static void take_over(volatile struct Controller* controller) {
    controller->control |= CONTROL_AHCI;
    if (controller->more_abilities & ABLE_OWNER) {
        controller->owner |= OWNER_WE;
        wait_for(&controller->owner, OWNER_BIOS | OWNER_BIOS_BUSY, 0, TIME_CONTROLLER);
    }
    controller->control &= ~CONTROL_INTERRUPTS; // we look ourselves
}

static bool start_disk(volatile struct Port* port, struct BlockDevice* device) {
    struct Disk* disk = &found[num_found];

    if (!wait_for(&port->disk_status, STATUS_BUSY | STATUS_DATA, 0, TIME_COMMAND) || port->kind != KIND_DISK) {
        return false;
    }

    disk->port = port;
    port->control = (port->control & ~PORT_STATE_MASK) | PORT_ACTIVE;
    port->control |= PORT_START;
    if (!run_command(disk, COMMAND_IDENTIFY, 0, 0, SECTOR_SIZE, false)) {
        return false;
    }

    const uint16_t* info = (const uint16_t*) buffer;
    if (!disk_info_read(info, device) || !disk_info_is_48_bit(info)) {
        return false;
    }
    device->id = num_found;
    device->read = ahci_read;
    device->read_many = ahci_read_many;
    device->write = ahci_write;
    device->write_many = ahci_write_many;
    device->flush = ahci_flush;
    num_found++;
    return true;
}

// Give a port its memory. Only then the disk can say that it is there.
static bool prepare_port(volatile struct Port* port, struct PortMemory* memory) {
    if (!stop_port(port)) {
        return false;
    }
    memset(memory, 0, PAGE_SIZE);
    port->list_low = (uint64_t) memory->list;
    port->list_high = (uint64_t) memory->list >> 32;
    port->answers_low = (uint64_t) memory->answers;
    port->answers_high = (uint64_t) memory->answers >> 32;
    port->interrupts_on = 0;
    clear_errors(port);
    port->control |= PORT_ANSWERS;
    port->control |= PORT_POWER | PORT_SPIN_UP;
    return true;
}

static int start_controller(volatile struct Controller* controller, struct BlockDevice* disks, int most_disks) {
    struct PortMemory* memory[MAX_PORTS] = { NULL };
    bool is_64_bit = controller->abilities >> 31;
    int count = 0;

    take_over(controller);
    for (int i = 0; i < MAX_PORTS; i++) {
        if (!(controller->ports & 1u << i)) {
            continue;
        }
        memory[i] = pages_alloc(1);
        if (memory[i] != NULL && !is_64_bit && (uint64_t) memory[i] >> 32 != 0) {
            pages_free(memory[i], 1); // an old controller that can't reach it
            memory[i] = NULL;
        }
        if (memory[i] != NULL && !prepare_port(&controller->port[i], memory[i])) {
            pages_free(memory[i], 1); // nothing in it was given to the port yet
            memory[i] = NULL;
        }
    }

    uint64_t start = timer_ms();
    for (int i = 0; i < MAX_PORTS; i++) {
        volatile struct Port* port = &controller->port[i];

        if (memory[i] == NULL) {
            continue;
        }
        // all together, because most ports are usually empty
        while ((port->link & LINK_STATE) != LINK_READY && timer_ms() - start < TIME_LINK) {
            __asm__ volatile ("pause");
        }
        if ((port->link & LINK_STATE) != LINK_NOTHING && wait_for(&port->link, LINK_STATE, LINK_READY, TIME_CONTROLLER)
            && count < most_disks && num_found < MAX_PORTS) {
            port->link_errors = 0xFFFFFFFF;
            found[num_found].memory = memory[i];
            if (start_disk(port, &disks[count])) {
                count++;
                continue;
            }
        }
        if (stop_port(port)) {
            port->list_low = port->list_high = port->answers_low = port->answers_high = 0;
            pages_free(memory[i], 1);
        }
    }
    return count;
}

int ahci_find_disks(struct BlockDevice* disks, int most_disks) {
    struct PciDevice device;
    uint32_t position = 0;
    int count = 0;

    while (pci_next(&position, &device)) {
        if (device.class_code != CLASS_DISK || device.subclass != SUBCLASS_SATA || device.interface != INTERFACE_AHCI) {
            continue;
        }

        uint64_t address = pci_memory_address(&device, AHCI_BAR);
        if (address != 0 && paging_add_device(address, AHCI_SIZE)) {
            pci_enable(&device);
            count += start_controller((volatile struct Controller*) address, disks + count, most_disks - count);
        }
    }

    return count;
}
