#include "nvme.h"
#include "disk_info.h"
#include "pages.h"
#include "paging.h"
#include "pci.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

// NVMe disks are connected without anything in between. We put a command in a queue in
// memory and "ring a doorbell". The disk reads it, copies the data by itself, and puts
// an answer in another queue. There are two pairs: one to manage the disk, and one for
// reading and writing.

#define CLASS_DISK 0x01
#define SUBCLASS_NVME 0x08
#define INTERFACE_NVME 0x02
#define NVME_BAR 0
#define NVME_SIZE 0x2000
#define MAX_CONTROLLERS 4
#define MOST_PARTS 16 // one controller can show several disks; look at this many

struct Registers {
    uint32_t abilities_low;
    uint32_t abilities_high;
    uint32_t version;
    uint32_t interrupts_off;
    uint32_t interrupts_on;
    uint32_t settings;
    uint32_t reserved;
    uint32_t status;
    uint32_t reset;
    uint32_t manage_sizes;
    uint32_t manage_commands_low; // two halves, because some can't take 8 bytes at once
    uint32_t manage_commands_high;
    uint32_t manage_answers_low;
    uint32_t manage_answers_high;
};

#define DOORBELLS 0x1000

// Settings: switch it on, with commands of 64 (2^6) bytes and answers of 16 (2^4)
#define SETTINGS_ON (1u | 6u << 16 | 4u << 20)
#define STATUS_READY (1u << 0)
#define STATUS_BROKEN (1u << 1)

#define MANAGE_NEW_COMMANDS 0x01
#define MANAGE_NEW_ANSWERS 0x05
#define MANAGE_IDENTIFY 0x06
#define DISK_FLUSH 0x00
#define DISK_WRITE 0x01
#define DISK_READ 0x02

#define IDENTIFY_PART 0
#define IDENTIFY_CONTROLLER 1

#define TIME_COMMAND 15000 // in ms
#define QUEUE_SIZE 8 // we only send one at a time
#define BUFFER_SIZE (BLOCK_MOST_SECTORS * SECTOR_SIZE)
#define BUFFER_PAGES (BUFFER_SIZE / PAGE_SIZE)

struct Command {
    uint32_t action; // and a number for it in the upper half
    uint32_t part; // the disk
    uint64_t reserved;
    uint64_t other;
    uint64_t address;
    uint64_t address_rest; // the second page, or a list of the pages after the first one
    uint32_t details[6];
};

struct Answer {
    uint32_t result;
    uint32_t reserved;
    uint16_t done_until;
    uint16_t queue;
    uint16_t number;
    uint16_t status; // the lowest bit changes each time around, so we see what is new
};

struct Queue {
    volatile struct Command* commands;
    volatile struct Answer* answers;
    uint32_t size;
    uint32_t next_command;
    uint32_t next_answer;
    uint32_t round; // 1, 0, 1...
};

struct Controller {
    volatile struct Registers* registers;
    uint32_t doorbell_step;
    uint32_t ready_time;
    uint32_t most_sectors;
    bool is_broken;
    struct Queue queues[2];
};

static struct Controller controllers[MAX_CONTROLLERS];
static int num_controllers = 0;

// The disk can't use the memory of programs, so everything goes through here.
static uint8_t buffer[BUFFER_SIZE] __attribute__((aligned(PAGE_SIZE)));
static uint64_t buffer_list[BUFFER_PAGES] __attribute__((aligned(PAGE_SIZE)));

static void barrier() {
    __asm__ volatile ("" : : : "memory");
}

static volatile uint32_t* doorbell(struct Controller* controller, int queue, bool is_answer) {
    return (volatile uint32_t*) ((uint64_t) controller->registers + DOORBELLS + (queue * 2 + is_answer) * controller->doorbell_step);
}

// Send a command, and wait for the answer. The data goes to or from the buffer.
static bool run_command(struct Controller* controller, int number, const struct Command* command) {
    struct Queue* queue = &controller->queues[number];
    volatile struct Answer* answer = &queue->answers[queue->next_answer];
    uint32_t id = queue->next_command;
    uint64_t start = timer_ms();

    if (controller->is_broken) {
        return false;
    }

    queue->commands[id] = *command;
    queue->commands[id].action |= id << 16;
    barrier();
    queue->next_command = (id + 1) % queue->size;
    *doorbell(controller, number, false) = queue->next_command;

    while ((answer->status & 1u) != queue->round) {
        if (timer_ms() - start > TIME_COMMAND || (controller->registers->status & STATUS_BROKEN)) {
            // it could still use the buffer later, so stop using the disk
            controller->is_broken = true;
            controller->registers->settings = 0;
            return false;
        }
        __asm__ volatile ("pause");
    }
    barrier();

    bool is_good = answer->status >> 1 == 0 && answer->number == id;
    queue->next_answer = (queue->next_answer + 1) % queue->size;
    if (queue->next_answer == 0) {
        queue->round = !queue->round;
    }
    *doorbell(controller, number, true) = queue->next_answer;
    return is_good;
}

// ---- Reading and writing ----

// The id of a disk is its controller, and its part in the upper half.
static struct Controller* controller_of(const struct BlockDevice* device) {
    return &controllers[device->id & 0xFFFF];
}

static bool transfer(struct BlockDevice* device, uint32_t action, uint64_t sector, uint32_t count) {
    struct Command command = { .action = action, .part = device->id >> 16 };

    if (count == 0 || count > controller_of(device)->most_sectors || sector >= device->num_sectors || count > device->num_sectors - sector) {
        return false;
    }

    uint32_t pages = (count * SECTOR_SIZE + PAGE_SIZE - 1) / PAGE_SIZE;
    command.address = (uint64_t) buffer;
    command.address_rest = pages == 1 ? 0 : pages == 2 ? buffer_list[0] : (uint64_t) buffer_list;
    command.details[0] = sector;
    command.details[1] = sector >> 32;
    command.details[2] = count - 1;
    return run_command(controller_of(device), 1, &command);
}

static bool nvme_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    uint32_t most = controller_of(device)->most_sectors;

    if (count == 0 || count > BLOCK_MOST_SECTORS) {
        return false;
    }
    for (uint32_t done = 0; done < count;) {
        uint32_t part = count - done < most ? count - done : most;

        if (!transfer(device, DISK_READ, sector + done, part)) {
            return false;
        }
        memcpy((uint8_t*) data + done * SECTOR_SIZE, buffer, part * SECTOR_SIZE);
        done += part;
    }
    return true;
}

static bool nvme_read(struct BlockDevice* device, uint64_t sector, void* data) {
    return nvme_read_many(device, sector, 1, data);
}

static bool nvme_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    uint32_t most = controller_of(device)->most_sectors;

    if (count == 0 || count > BLOCK_MOST_SECTORS) {
        return false;
    }
    for (uint32_t done = 0; done < count;) {
        uint32_t part = count - done < most ? count - done : most;

        memcpy(buffer, (const uint8_t*) data + done * SECTOR_SIZE, part * SECTOR_SIZE);
        if (!transfer(device, DISK_WRITE, sector + done, part)) {
            return false;
        }
        done += part;
    }
    return true;
}

static bool nvme_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    return nvme_write_many(device, sector, 1, data);
}

static bool nvme_flush(struct BlockDevice* device) {
    const struct Command command = { .action = DISK_FLUSH, .part = device->id >> 16 };

    return run_command(controller_of(device), 1, &command);
}

// ---- Finding them ----

static bool wait_until(struct Controller* controller, bool is_on) {
    uint64_t start = timer_ms();

    while ((controller->registers->status & STATUS_READY) != (is_on ? STATUS_READY : 0)) {
        if (timer_ms() - start > controller->ready_time || (is_on && (controller->registers->status & STATUS_BROKEN))) {
            return false;
        }
        __asm__ volatile ("pause");
    }
    return true;
}

static bool make_queue(struct Queue* queue, uint32_t size) {
    uint8_t* memory = pages_alloc(2);

    if (memory == NULL) {
        return false;
    }
    memset(memory, 0, 2 * PAGE_SIZE);
    *queue = (struct Queue) { .commands = (void*) memory, .answers = (void*) (memory + PAGE_SIZE), .size = size, .round = 1 };
    return true;
}

static void free_queue(struct Queue* queue) {
    if (queue->commands != NULL) {
        pages_free((void*) queue->commands, 2);
        queue->commands = NULL;
    }
}

static bool identify(struct Controller* controller, uint32_t what, uint32_t part) {
    const struct Command command = { .action = MANAGE_IDENTIFY, .part = part, .address = (uint64_t) buffer, .details = { what } };

    return run_command(controller, 0, &command);
}

// The queue for answers comes first, because the one for commands uses it.
static bool connect_queue(struct Controller* controller) {
    const struct Queue* queue = &controller->queues[1];
    uint32_t number_and_size = 1 | (queue->size - 1) << 16;
    const struct Command answers = {
        .action = MANAGE_NEW_ANSWERS, .address = (uint64_t) queue->answers, .details = { number_and_size, 1 },
    };
    const struct Command commands = {
        .action = MANAGE_NEW_COMMANDS, .address = (uint64_t) queue->commands, .details = { number_and_size, 1 | 1 << 16 },
    };

    return run_command(controller, 0, &answers) && run_command(controller, 0, &commands);
}

static bool start_controller(struct Controller* controller) {
    volatile struct Registers* registers = controller->registers;
    uint32_t low = registers->abilities_low;
    uint32_t high = registers->abilities_high;
    uint32_t most_entries = (low & 0xFFFF) + 1;
    uint32_t size = most_entries < QUEUE_SIZE ? most_entries : QUEUE_SIZE;

    controller->doorbell_step = 4 << (high & 15);
    controller->ready_time = ((low >> 24) + 1) * 500;
    if ((high >> 16 & 15) != 0 || size < 2) {
        return false; // it only works with bigger pages than ours
    }

    // UEFI or the BIOS may have used it
    registers->settings &= ~1u;
    if (!wait_until(controller, false) || !make_queue(&controller->queues[0], size) || !make_queue(&controller->queues[1], size)) {
        return false;
    }

    registers->interrupts_off = 0xFFFFFFFF; // we look ourselves
    registers->manage_sizes = (size - 1) | (size - 1) << 16;
    registers->manage_commands_low = (uint64_t) controller->queues[0].commands;
    registers->manage_commands_high = (uint64_t) controller->queues[0].commands >> 32;
    registers->manage_answers_low = (uint64_t) controller->queues[0].answers;
    registers->manage_answers_high = (uint64_t) controller->queues[0].answers >> 32;
    barrier();
    registers->settings = SETTINGS_ON;
    return wait_until(controller, true) && connect_queue(controller);
}

// Add the parts of a controller. Nearly always there is only one.
static int add_disks(struct Controller* controller, struct BlockDevice* disks, int most_disks) {
    char name[40];
    int count = 0;

    if (!identify(controller, IDENTIFY_CONTROLLER, 0)) {
        return 0;
    }
    memcpy(name, buffer + 24, sizeof(name));
    uint32_t most_pages = buffer[77] == 0 || buffer[77] >= 4 ? BUFFER_PAGES : 1u << buffer[77];
    uint32_t num_parts;
    memcpy(&num_parts, buffer + 516, sizeof(num_parts));
    controller->most_sectors = most_pages * (PAGE_SIZE / SECTOR_SIZE);

    for (uint32_t part = 1; part <= num_parts && part <= MOST_PARTS && count < most_disks; part++) {
        struct BlockDevice* disk = &disks[count];
        uint32_t format;

        if (!identify(controller, IDENTIFY_PART, part)) {
            continue;
        }
        memset(disk, 0, sizeof(*disk));
        memcpy(&disk->num_sectors, buffer, sizeof(disk->num_sectors));
        memcpy(&format, buffer + 128 + (buffer[26] & 15) * 4, sizeof(format));
        // only sectors of 512 (2^9) bytes, without extra bytes
        if (disk->num_sectors == 0 || (format >> 16 & 0xFF) != 9 || (format & 0xFFFF) != 0) {
            continue;
        }

        disk_info_set_name(disk, name);
        disk->id = (uint32_t) (controller - controllers) | part << 16;
        disk->read = nvme_read;
        disk->read_many = nvme_read_many;
        disk->write = nvme_write;
        disk->write_many = nvme_write_many;
        disk->flush = nvme_flush;
        count++;
    }
    return count;
}

int nvme_find_disks(struct BlockDevice* disks, int most_disks) {
    struct PciDevice device;
    uint32_t position = 0;
    int count = 0;

    for (int i = 0; i < BUFFER_PAGES - 1; i++) {
        buffer_list[i] = (uint64_t) buffer + (i + 1) * PAGE_SIZE;
    }

    while (num_controllers < MAX_CONTROLLERS && count < most_disks && pci_next(&position, &device)) {
        if (device.class_code != CLASS_DISK || device.subclass != SUBCLASS_NVME || device.interface != INTERFACE_NVME) {
            continue;
        }

        struct Controller* controller = &controllers[num_controllers];
        uint64_t address = pci_memory_address(&device, NVME_BAR);
        if (address == 0 || !paging_add_device(address, NVME_SIZE)) {
            continue;
        }
        pci_enable(&device);
        memset(controller, 0, sizeof(*controller));
        controller->registers = (volatile struct Registers*) address;

        int added = start_controller(controller) ? add_disks(controller, disks + count, most_disks - count) : 0;
        if (added > 0) {
            count += added;
            num_controllers++;
            continue;
        }

        // the memory can only be used for something else when it is really off
        controller->registers->settings = 0;
        if (wait_until(controller, false)) {
            free_queue(&controller->queues[0]);
            free_queue(&controller->queues[1]);
        }
    }

    return count;
}
