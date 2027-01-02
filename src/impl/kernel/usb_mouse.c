#include "usb_mouse.h"
#include "mouse.h"
#include "string.h"

// The description is a list of small commands. Some say something about all fields that come
// after them, and others only about the next ones.
#define MAIN 0
#define GLOBAL 1
#define LOCAL 2
#define LONG_COMMAND 0xFE

#define INPUT 8

#define PAGE 0
#define SIZE 7
#define NUMBER 8
#define COUNT 9
#define PUSH 10
#define POP 11

#define USAGE 0
#define FIRST_USAGE 1

#define IS_CONSTANT (1 << 0) // only there to fill a byte
#define IS_RELATIVE (1 << 2)

#define PAGE_DESKTOP (1 << 16)
#define PAGE_BUTTONS (9 << 16)
#define USAGE_X (PAGE_DESKTOP | 0x30)
#define USAGE_Y (PAGE_DESKTOP | 0x31)
#define USAGE_WHEEL (PAGE_DESKTOP | 0x38)
#define USAGE_LEFT (PAGE_BUTTONS | 1)
#define USAGE_RIGHT (PAGE_BUTTONS | 2)

#define MOST_USAGES 16
#define MOST_PUSHED 4
#define MOST_FIELDS 1024
#define MOST_BITS 4096

struct Global {
    uint32_t page;
    uint32_t size;
    uint32_t count;
    uint8_t number;
};

struct Reader {
    struct Global now;
    struct Global pushed[MOST_PUSHED];
    int num_pushed;
    uint32_t usages[MOST_USAGES];
    uint32_t num_usages;
    bool is_range; // the usages go on from the last one
    uint16_t bits[256]; // how long each message is until now
};

static void use_field(struct Reader* reader, uint32_t usage, uint32_t flags, uint32_t bit, struct MouseReport* report) {
    bool is_button = usage == USAGE_LEFT || usage == USAGE_RIGHT;
    struct MouseField* field = usage == USAGE_X ? &report->x : usage == USAGE_Y ? &report->y : usage == USAGE_WHEEL ? &report->wheel
        : usage == USAGE_LEFT ? &report->left : usage == USAGE_RIGHT ? &report->right : NULL;

    if (field == NULL || field->size != 0 || reader->now.size == 0 || reader->now.size > 16 || (flags & IS_CONSTANT)
        || (!is_button && !(flags & IS_RELATIVE))) { // or it says where it is, like a tablet
        return;
    }
    // everything must be in the same message
    if (report->x.size + report->y.size + report->left.size + report->right.size + report->wheel.size == 0) {
        report->number = reader->now.number;
    }
    if (report->number == reader->now.number) {
        *field = (struct MouseField) { .bit = bit, .size = reader->now.size };
    }
}

// False if it can't be right.
static bool add_fields(struct Reader* reader, uint32_t flags, struct MouseReport* report) {
    uint16_t* bits = &reader->bits[reader->now.number];

    if (reader->now.count > MOST_FIELDS || reader->now.size > 64 || *bits + reader->now.count * reader->now.size > MOST_BITS) {
        return false;
    }
    for (uint32_t i = 0; i < reader->now.count; i++) {
        uint32_t last = reader->num_usages > 0 ? reader->num_usages - 1 : 0;
        uint32_t usage = reader->num_usages == 0 ? 0 : i <= last ? reader->usages[i] : reader->usages[last] + (reader->is_range ? i - last : 0);

        use_field(reader, usage, flags, *bits, report);
        *bits += reader->now.size;
    }
    return true;
}

static void change_global(struct Reader* reader, uint8_t what, uint32_t value) {
    switch (what) {
        case PAGE: reader->now.page = value; break;
        case SIZE: reader->now.size = value; break;
        case NUMBER: reader->now.number = value; break;
        case COUNT: reader->now.count = value; break;
        case PUSH:
            if (reader->num_pushed < MOST_PUSHED) {
                reader->pushed[reader->num_pushed++] = reader->now;
            }
            break;
        case POP:
            if (reader->num_pushed > 0) {
                reader->now = reader->pushed[--reader->num_pushed];
            }
            break;
    }
}

bool usb_mouse_understand(const uint8_t* data, uint32_t size, struct MouseReport* report) {
    struct Reader reader;
    uint32_t place = 0;

    memset(&reader, 0, sizeof(reader));
    memset(report, 0, sizeof(*report));
    while (place < size) {
        uint8_t command = data[place++];
        uint32_t length = (command & 3) == 3 ? 4 : command & 3;
        uint8_t type = command >> 2 & 3;
        uint8_t what = command >> 4;
        uint32_t value = 0;

        if (command == LONG_COMMAND) {
            place += place < size ? 2u + data[place] : 0; // nobody uses these
            continue;
        }
        if (length > size - place) {
            return false;
        }
        for (uint32_t i = 0; i < length; i++) {
            value |= (uint32_t) data[place++] << 8 * i;
        }
        if (type == GLOBAL) {
            change_global(&reader, what, value);
        } else if (type == LOCAL && (what == USAGE || what == FIRST_USAGE) && reader.num_usages < MOST_USAGES) {
            reader.usages[reader.num_usages++] = length == 4 ? value : reader.now.page << 16 | value;
            reader.is_range = what == FIRST_USAGE;
        } else if (type == MAIN) {
            if (what == INPUT && !add_fields(&reader, value, report)) {
                return false;
            }
            reader.num_usages = 0;
            reader.is_range = false;
        }
    }
    report->size = (reader.bits[report->number] + 7) / 8 + (report->number != 0);
    return report->x.size > 1 && report->y.size > 1 && report->left.size > 0;
}

static int read_field(const struct MouseField* field, const uint8_t* data) {
    uint32_t value = 0;

    for (uint32_t i = 0; i < field->size; i++) {
        uint32_t bit = field->bit + i;

        value |= (uint32_t) (data[bit / 8] >> bit % 8 & 1) << i;
    }
    bool is_negative = field->size > 1 && value >> (field->size - 1) != 0;
    return (int) value - (is_negative ? 1 << field->size : 0);
}

bool usb_mouse_read(const struct MouseReport* report, const uint8_t* data, uint32_t size, struct MouseMessage* message) {
    if (size < report->size || (report->number != 0 && data[0] != report->number)) {
        return false;
    }
    data += report->number != 0;
    *message = (struct MouseMessage) {
        .x = read_field(&report->x, data),
        .y = read_field(&report->y, data),
        .wheel = -read_field(&report->wheel, data), // they count up
        .buttons = (read_field(&report->left, data) != 0 ? MOUSE_BUTTON_LEFT : 0) | (read_field(&report->right, data) != 0 ? MOUSE_BUTTON_RIGHT : 0),
    };
    return true;
}
