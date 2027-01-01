#include "graphics.h"
#include "bios.h"
#include "boot_info.h"
#include "paging.h"
#include "string.h"

#include <stddef.h>

// VBE, the standard way to ask the BIOS for graphics modes
#define VBE_GET_INFO 0x4F00
#define VBE_GET_MODE 0x4F01
#define VBE_SET_MODE 0x4F02
#define VBE_WORKED 0x004F
#define VBE_LINEAR (1 << 14) // all pixels in a row, instead of 64 KB at a time
#define TEXT_MODE 0x0003

#define MODE_SUPPORTED (1 << 0)
#define MODE_GRAPHICS (1 << 4)
#define MODE_LINEAR (1 << 7)
#define MODE_DIRECT_COLOR 6
#define MODE_LIST_END 0xFFFF
#define MAX_MODES 512

#define BEST_WIDTH 1024
#define BEST_HEIGHT 768
#define MIN_WIDTH 800
#define MIN_HEIGHT 600

struct VbeInfo {
    char signature[4];
    uint16_t version;
    uint32_t maker;
    uint32_t abilities;
    uint16_t modes_offset;
    uint16_t modes_segment;
    uint8_t rest[BIOS_BUFFER_SIZE - 18];
} __attribute__((packed));

struct VbeMode {
    uint16_t attributes;
    uint8_t unused1[14];
    uint16_t row_bytes;
    uint16_t width;
    uint16_t height;
    uint8_t unused2[3];
    uint8_t bits;
    uint8_t unused3;
    uint8_t memory_model;
    uint8_t unused4[3];
    uint8_t red_size;
    uint8_t red_place;
    uint8_t green_size;
    uint8_t green_place;
    uint8_t blue_size;
    uint8_t blue_place;
    uint8_t unused5[3];
    uint32_t address;
    uint8_t unused6[6];
    uint16_t linear_row_bytes; // since version 3
    uint8_t rest[BIOS_BUFFER_SIZE - 52];
} __attribute__((packed));

static bool call(uint32_t function, uint32_t ebx, uint32_t ecx, void* buffer) {
    struct BiosRegisters registers = { .eax = function, .ebx = ebx, .ecx = ecx, .edi = buffer != NULL ? BIOS_BUFFER : 0 };

    bios_video(&registers, buffer);
    return (registers.eax & 0xFFFF) == VBE_WORKED;
}

// Get the list of modes. It can be in the info itself, or anywhere the BIOS can
// reach.
static int read_modes(const struct VbeInfo* info, uint16_t modes[MAX_MODES]) {
    uint32_t address = info->modes_segment * 16 + info->modes_offset;
    int count = 0;

    while (count < MAX_MODES) {
        uint32_t place = address + 2 * count;
        uint16_t mode;

        if (place >= BIOS_BUFFER && place + 2 <= BIOS_BUFFER + BIOS_BUFFER_SIZE) {
            memcpy(&mode, (const uint8_t*) info + (place - BIOS_BUFFER), sizeof(mode));
        } else if (place >= 0x1000 && place < 0x100000) {
            memcpy(&mode, (const void*) (uint64_t) place, sizeof(mode));
        } else {
            break;
        }
        if (mode == MODE_LIST_END) {
            break;
        }
        modes[count++] = mode;
    }
    return count;
}

static uint32_t get_row_bytes(const struct VbeInfo* info, const struct VbeMode* mode) {
    return info->version >= 0x300 && mode->linear_row_bytes != 0 ? mode->linear_row_bytes : mode->row_bytes;
}

static bool is_usable(const struct VbeInfo* info, const struct VbeMode* mode) {
    uint32_t needed = MODE_SUPPORTED | MODE_GRAPHICS | MODE_LINEAR;
    uint32_t row_bytes = get_row_bytes(info, mode);

    return (mode->attributes & needed) == needed && mode->memory_model == MODE_DIRECT_COLOR && mode->bits == 32
        && mode->red_size == 8 && mode->red_place == 16 && mode->green_size == 8 && mode->green_place == 8
        && mode->blue_size == 8 && mode->blue_place == 0
        && mode->width >= MIN_WIDTH && mode->height >= MIN_HEIGHT && mode->width <= GRAPHICS_MAX_WIDTH && mode->height <= GRAPHICS_MAX_HEIGHT
        && row_bytes >= mode->width * 4u && row_bytes % 4 == 0
        && mode->address >= 0x100000 && mode->address % 4096 == 0
        && (uint64_t) mode->address + row_bytes * mode->height <= 1ull << 32;
}

// Lower is better: what someone chose, then the best size, and otherwise the smallest.
static uint32_t rate(const struct VbeMode* mode, uint32_t size) {
    if ((mode->width | (uint32_t) mode->height << 16) == size) {
        return 0;
    }
    return mode->width == BEST_WIDTH && mode->height == BEST_HEIGHT ? 1 : (uint32_t) mode->width * mode->height;
}

// ---- The sizes to choose from ----

static uint32_t sizes[GRAPHICS_MOST_SIZES];
static int num_sizes = 0;

static uint32_t count_pixels(uint32_t size) {
    return (size & 0xFFFF) * (size >> 16);
}

// Put it in its place. If there are too many, the biggest are left out.
static void add_size(uint32_t width, uint32_t height) {
    uint32_t size = width | height << 16;
    int place = 0;

    while (place < num_sizes && sizes[place] != size && count_pixels(sizes[place]) <= count_pixels(size)) {
        place++;
    }
    if (place == GRAPHICS_MOST_SIZES || (place < num_sizes && sizes[place] == size)) {
        return;
    }
    num_sizes += num_sizes < GRAPHICS_MOST_SIZES;
    memmove(&sizes[place + 1], &sizes[place], (num_sizes - place - 1) * sizeof(sizes[0]));
    sizes[place] = size;
}

int graphics_get_sizes(uint32_t list[GRAPHICS_MOST_SIZES]) {
    if (boot_info_get_screen(NULL)) {
        return boot_info_get_screen_sizes(list);
    }
    memcpy(list, sizes, num_sizes * sizeof(sizes[0]));
    return num_sizes;
}

bool graphics_needs_restart() {
    return boot_info_get_screen(NULL); // only UEFI itself can change it, and that is gone
}

bool graphics_start(struct Graphics* graphics, uint32_t size) {
    static struct VbeInfo info;
    static struct VbeMode mode;
    static uint16_t modes[MAX_MODES];
    struct VbeMode* best = NULL;
    static struct VbeMode best_mode;
    uint16_t best_number = 0;

    if (boot_info_get_screen(graphics)) {
        return graphics->width >= MIN_WIDTH && graphics->height >= MIN_HEIGHT;
    }

    memset(&info, 0, sizeof(info));
    memcpy(info.signature, "VBE2", 4); // ask for everything since version 2
    if (!call(VBE_GET_INFO, 0, 0, &info) || memcmp(info.signature, "VESA", 4) != 0 || info.version < 0x200) {
        return false;
    }

    int count = read_modes(&info, modes);
    for (int i = 0; i < count; i++) {
        memset(&mode, 0, sizeof(mode));
        if (!call(VBE_GET_MODE, 0, modes[i], &mode) || !is_usable(&info, &mode)) {
            continue;
        }
        add_size(mode.width, mode.height);
        if (best == NULL || rate(&mode, size) < rate(best, size)) {
            best_mode = mode;
            best = &best_mode;
            best_number = modes[i];
        }
    }
    if (best == NULL) {
        return false;
    }

    uint32_t row_bytes = get_row_bytes(&info, best);
    if (!paging_speed_up_screen(best->address, (uint64_t) row_bytes * best->height) || !call(VBE_SET_MODE, best_number | VBE_LINEAR, 0, NULL)) {
        graphics_end(); // it may have changed something
        return false;
    }

    *graphics = (struct Graphics) {
        .memory = (uint32_t*) (uint64_t) best->address,
        .width = best->width,
        .height = best->height,
        .row_length = row_bytes / 4,
    };
    return true;
}

void graphics_end() {
    struct BiosRegisters registers = { .eax = TEXT_MODE };

    if (boot_info_get_screen(NULL)) {
        return; // text_screen.c takes care of that
    }
    bios_video(&registers, NULL);
}
