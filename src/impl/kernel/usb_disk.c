#include "disk_info.h"
#include "drives.h"
#include "memory.h"
#include "string.h"
#include "timer.h"
#include "usb_drivers.h"
#include "usb_controller.h"

#include <stddef.h>

// Flash drives and other disks with USB. They understand the same commands as old SCSI
// disks. Each goes in an envelope, then comes the data, and then a receipt.

#define MOST_DISKS 8
#define MOST_PARTS 4 // a card reader can have several, and each looks like a disk

#define SUBCLASS_SCSI 6
#define PROTOCOL_ENVELOPES 0x50

#define TO_INTERFACE 0x21
#define TO_ENDPOINT 0x02
#define CLEAR_FEATURE 1
#define ENDPOINT_STOPPED 0
#define DISK_RESET 0xFF
#define GET_LAST_PART 0xFE

#define ENVELOPE_MARK 0x43425355
#define RECEIPT_MARK 0x53425355
#define ENVELOPE_SIZE 31
#define RECEIPT_SIZE 13
#define RECEIPT_AT 64 // in the buffer, after the envelope

#define TEST_READY 0x00
#define GET_PROBLEM 0x03
#define GET_NAME 0x12
#define GET_SIZE 0x25
#define READ_10 0x28
#define WRITE_10 0x2A
#define SAVE_ALL 0x35
#define READ_16 0x88
#define WRITE_16 0x8A
#define GET_SIZE_16 0x9E

#define KIND_DISK 0x00
#define KIND_SIMPLE_DISK 0x0E

#define PROBLEM_NOT_READY 2
#define PROBLEM_UNKNOWN_COMMAND 5
#define PROBLEM_CHANGED 6 // it only wants to tell that it was just plugged in
#define PROBLEM_NO_ANSWER 0xFF

#define TIME_ENVELOPE 5000 // ms
#define TIME_DATA 20000
#define TIME_READY 4000
#define TRIES 3

#define BUFFER_SIZE (BLOCK_MOST_SECTORS * SECTOR_SIZE)

struct Envelope {
    uint32_t mark;
    uint32_t number;
    uint32_t length;
    uint8_t direction;
    uint8_t part;
    uint8_t command_length;
    uint8_t command[16];
} __attribute__((packed));

struct Receipt {
    uint32_t mark;
    uint32_t number;
    uint32_t left;
    uint8_t status;
} __attribute__((packed));

struct UsbDisk {
    struct UsbDevice* device; // NULL if this isn't used
    struct UsbPipe* in;
    struct UsbPipe* out;
    uint8_t interface;
    uint8_t part;
    uint32_t number;
    struct BlockDevice disk;
};

static struct UsbDisk usb_disks[MOST_DISKS];

// The controller can't use the memory of programs, so everything goes through here. Only
// one transfer happens at a time. It may not cross a multiple of 64 KB.
static uint8_t buffer[BUFFER_SIZE] __attribute__((aligned(BUFFER_SIZE)));

// ---- Commands ----

static void restart_pipe(struct UsbDisk* disk, struct UsbPipe* pipe) {
    controller_control(disk->device, (struct UsbRequest) { .type = TO_ENDPOINT, .request = CLEAR_FEATURE, .value = ENDPOINT_STOPPED, .index = pipe->address });
    controller_clean(pipe);
}

static void reset_disk(struct UsbDisk* disk) {
    controller_control(disk->device, (struct UsbRequest) { .type = TO_INTERFACE, .request = DISK_RESET, .index = disk->interface });
    restart_pipe(disk, disk->in);
    restart_pipe(disk, disk->out);
}

// The data goes to or from the buffer. Returns how much there was, or -1. *is_refused: the
// disk understood, but can't do it.
static int send_command(struct UsbDisk* disk, const uint8_t* command, uint8_t command_length, bool is_in, uint32_t length, bool* is_refused) {
    struct Envelope* envelope = (struct Envelope*) (disk->device->buffer + USB_DRIVER_BUFFER);
    volatile struct Receipt* receipt = (volatile struct Receipt*) ((uint8_t*) envelope + RECEIPT_AT);
    int done = 0;

    *is_refused = false;
    *envelope = (struct Envelope) {
        .mark = ENVELOPE_MARK, .number = ++disk->number, .length = length, .direction = is_in ? USB_IN : 0,
        .part = disk->part, .command_length = command_length,
    };
    memcpy(envelope->command, command, command_length);
    if (controller_transfer(disk->out, envelope, ENVELOPE_SIZE, TIME_ENVELOPE) != ENVELOPE_SIZE) {
        reset_disk(disk);
        return -1;
    }

    if (length > 0) {
        struct UsbPipe* pipe = is_in ? disk->in : disk->out;

        done = controller_transfer(pipe, buffer, length, TIME_DATA);
        if (done == USB_STALLED) {
            restart_pipe(disk, pipe); // it has less than we want; the receipt says why
            done = 0;
        } else if (done < 0) {
            reset_disk(disk);
            return -1;
        }
    }

    receipt->mark = 0;
    int received = controller_transfer(disk->in, (void*) receipt, RECEIPT_SIZE, TIME_DATA);
    if (received == USB_STALLED) {
        restart_pipe(disk, disk->in);
        received = controller_transfer(disk->in, (void*) receipt, RECEIPT_SIZE, TIME_DATA);
    }
    if (received != RECEIPT_SIZE || receipt->mark != RECEIPT_MARK || receipt->number != disk->number || receipt->status > 1) {
        reset_disk(disk);
        return -1;
    }
    *is_refused = receipt->status == 1;
    if (receipt->left <= length && done > (int) (length - receipt->left)) {
        done = length - receipt->left;
    }
    return *is_refused ? -1 : done;
}

// Why was the last command refused?
static uint8_t get_problem(struct UsbDisk* disk) {
    const uint8_t command[6] = { GET_PROBLEM, 0, 0, 0, 18 };
    bool is_refused;

    return send_command(disk, command, sizeof(command), true, 18, &is_refused) >= 3 ? buffer[2] & 15 : PROBLEM_NO_ANSWER;
}

static bool is_there(const struct UsbDisk* disk) {
    return disk->device != NULL;
}

// Returns 0, or the problem.
static uint8_t run(struct UsbDisk* disk, const uint8_t* command, uint8_t command_length, bool is_in, uint32_t length, int least) {
    uint8_t problem = PROBLEM_NO_ANSWER;

    for (int i = 0; i < TRIES && is_there(disk); i++) {
        bool is_refused;

        if (send_command(disk, command, command_length, is_in, length, &is_refused) >= least) {
            return 0;
        }
        problem = is_refused ? get_problem(disk) : PROBLEM_NO_ANSWER;
        if (problem != PROBLEM_CHANGED && problem != PROBLEM_NO_ANSWER) {
            break;
        }
    }
    return problem;
}

// ---- Reading and writing ----

static void put_big(uint8_t* place, uint64_t value, int size) {
    for (int i = 0; i < size; i++) {
        place[i] = value >> 8 * (size - 1 - i);
    }
}

static uint64_t get_big(const uint8_t* place, int size) {
    uint64_t value = 0;

    for (int i = 0; i < size; i++) {
        value = value << 8 | place[i];
    }
    return value;
}

static bool transfer(struct BlockDevice* device, bool is_in, uint64_t sector, uint32_t count) {
    struct UsbDisk* disk = &usb_disks[device->id];
    bool is_far = sector + count > 0xFFFFFFFF;
    uint8_t command[16] = { 0 };

    if (!is_there(disk) || count == 0 || count > BLOCK_MOST_SECTORS || sector >= device->num_sectors || count > device->num_sectors - sector) {
        return false;
    }
    if (is_far) {
        command[0] = is_in ? READ_16 : WRITE_16;
        put_big(command + 2, sector, 8);
        put_big(command + 10, count, 4);
    } else {
        command[0] = is_in ? READ_10 : WRITE_10;
        put_big(command + 2, sector, 4);
        put_big(command + 7, count, 2);
    }
    return run(disk, command, is_far ? 16 : 10, is_in, count * SECTOR_SIZE, count * SECTOR_SIZE) == 0;
}

static bool usb_read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    if (!transfer(device, true, sector, count)) {
        return false;
    }
    memcpy(data, buffer, count * SECTOR_SIZE);
    return true;
}

static bool usb_read(struct BlockDevice* device, uint64_t sector, void* data) {
    return usb_read_many(device, sector, 1, data);
}

static bool usb_write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    if (count > BLOCK_MOST_SECTORS) {
        return false;
    }
    // a problem uses the same buffer, so it has to be there again for another try
    for (int i = 0; i < 2; i++) {
        memcpy(buffer, data, count * SECTOR_SIZE);
        if (transfer(device, false, sector, count)) {
            return true;
        }
    }
    return false;
}

static bool usb_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    return usb_write_many(device, sector, 1, data);
}

static bool usb_flush(struct BlockDevice* device) {
    const uint8_t command[10] = { SAVE_ALL };
    struct UsbDisk* disk = &usb_disks[device->id];
    uint8_t problem = is_there(disk) ? run(disk, command, sizeof(command), false, 0, 0) : PROBLEM_NO_ANSWER;

    return problem == 0 || problem == PROBLEM_UNKNOWN_COMMAND; // many don't need it
}

// ---- Coming and going ----

static bool wait_until_ready(struct UsbDisk* disk) {
    const uint8_t command[6] = { TEST_READY };
    uint64_t start = timer_ms();
    uint8_t problem;

    while ((problem = run(disk, command, sizeof(command), false, 0, 0)) != 0) {
        if (problem != PROBLEM_NOT_READY || timer_ms() - start > TIME_READY) {
            return false;
        }
        usb_wait(100);
    }
    return true;
}

static bool read_size(struct UsbDisk* disk) {
    const uint8_t command[10] = { GET_SIZE };
    const uint8_t big_command[16] = { GET_SIZE_16, 0x10, [13] = 32 };

    if (run(disk, command, sizeof(command), true, 8, 8) != 0) {
        return false;
    }
    uint64_t last = get_big(buffer, 4);
    uint32_t sector_size = get_big(buffer + 4, 4);
    if (last == 0xFFFFFFFF) {
        if (run(disk, big_command, sizeof(big_command), true, 32, 12) != 0) {
            return false;
        }
        last = get_big(buffer, 8);
        sector_size = get_big(buffer + 8, 4);
    }
    disk->disk.num_sectors = last + 1;
    return sector_size == SECTOR_SIZE && last > 0 && last + 1 != 0;
}

// The maker, and then the name
static bool read_name(struct UsbDisk* disk) {
    const uint8_t command[6] = { GET_NAME, 0, 0, 0, 36 };
    char name[40];
    int length = 0;

    if (run(disk, command, sizeof(command), true, 36, 36) != 0 || ((buffer[0] & 31) != KIND_DISK && (buffer[0] & 31) != KIND_SIMPLE_DISK)) {
        return false;
    }
    memset(name, ' ', sizeof(name));
    for (int i = 8; i < 32; i++) {
        bool is_space = buffer[i] <= ' ' || buffer[i] > '~';

        // only one space in a row
        if (!is_space || (length > 0 && name[length - 1] != ' ')) {
            name[length++] = is_space ? ' ' : buffer[i];
        }
    }
    if (length == 0) {
        memcpy(name, "USB drive", 9);
    }
    disk_info_set_name(&disk->disk, name);
    return true;
}

static struct UsbDisk* get_free() {
    for (int i = 0; i < MOST_DISKS; i++) {
        if (usb_disks[i].device == NULL) {
            return &usb_disks[i];
        }
    }
    return NULL;
}

bool usb_disk_start(struct UsbDevice* device, const struct UsbInterface* interface) {
    struct UsbEndpoint in;
    struct UsbEndpoint out;
    int last_part = 0;

    if (interface->subclass != SUBCLASS_SCSI || interface->protocol != PROTOCOL_ENVELOPES
        || !usb_find_endpoint(interface, USB_BULK, true, &in) || !usb_find_endpoint(interface, USB_BULK, false, &out)) {
        return false;
    }
    struct UsbPipe* in_pipe = controller_open(device, &in);
    struct UsbPipe* out_pipe = controller_open(device, &out);
    if (in_pipe == NULL || out_pipe == NULL) {
        return false;
    }

    if (controller_control(device, (struct UsbRequest) { .type = USB_IN | TO_INTERFACE, .request = GET_LAST_PART, .index = interface->number, .length = 1 }) == 1) {
        last_part = device->buffer[0] < MOST_PARTS ? device->buffer[0] : MOST_PARTS - 1;
    }

    // the buffer belongs to all disks
    usb_keep_others_waiting();
    bool has_any = false;
    for (int part = 0; part <= last_part; part++) {
        struct UsbDisk* disk = get_free();

        if (disk == NULL) {
            break;
        }
        *disk = (struct UsbDisk) { .device = device, .in = in_pipe, .out = out_pipe, .interface = interface->number, .part = part };
        if (!read_name(disk) || !wait_until_ready(disk) || !read_size(disk)) {
            disk->device = NULL;
            continue;
        }
        disk->disk.id = disk - usb_disks;
        disk->disk.read = usb_read;
        disk->disk.read_many = usb_read_many;
        disk->disk.write = usb_write;
        disk->disk.write_many = usb_write_many;
        disk->disk.flush = usb_flush;
        if (drives_add_disk(&disk->disk)) {
            has_any = true;
        } else {
            disk->device = NULL;
        }
    }
    return has_any;
}

void usb_disk_remove(struct UsbDevice* device) {
    for (int i = 0; i < MOST_DISKS; i++) {
        if (usb_disks[i].device == device) {
            usb_disks[i].device = NULL;
            drives_remove_disk(&usb_disks[i].disk);
        }
    }
}
