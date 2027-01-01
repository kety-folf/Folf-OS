#include "info.h"
#include "graphics.h"
#include "memory_map.h"
#include "string.h"

#define INFO_SIZE 65536
#define KEEP_FOR_MEMORY 40000 // at the end

enum TagType {
    TAG_END = 0,
    TAG_OPTIONS = 1,
    TAG_FILE = 3,
    TAG_MEMORY = 6,
    TAG_SCREEN = 8,
    TAG_SECTIONS = 9,
    TAG_ACPI_OLD = 14,
    TAG_ACPI_NEW = 15,
    TAG_SCREEN_SIZES = 0x666C6F46, // our own
};

#define ACPI_OLD_SIZE 20
#define ACPI_NEW_SIZE 36

static uint8_t* info;
static uint32_t length = 8; // its size, and 4 bytes that are always 0
static uint32_t tag_start;
static uint32_t sizes[GRAPHICS_MOST_SIZES];
static int num_sizes = 0;
static uint64_t memory_end = 0; // of the last part
static uint32_t memory_kind = 0;
static uint32_t memory_place; // where it is in the list

static void add(const void* data, uint32_t size) {
    memcpy(info + length, data, size);
    length += size;
}

static void add32(uint32_t value) {
    add(&value, sizeof(value));
}

static void add64(uint64_t value) {
    add(&value, sizeof(value));
}

static bool has_room(uint32_t size) {
    return size <= INFO_SIZE - KEEP_FOR_MEMORY - 64 && length + size <= INFO_SIZE - KEEP_FOR_MEMORY - 64;
}

static void start_tag(enum TagType type) {
    while (length % 8 != 0) {
        info[length++] = 0;
    }
    tag_start = length;
    add32(type);
    add32(0);
}

static void end_tag() {
    uint32_t size = length - tag_start;

    memcpy(info + tag_start + 4, &size, sizeof(size));
}

bool info_start() {
    info = memory_take(INFO_SIZE);
    if (info != NULL) {
        memset(info, 0, INFO_SIZE);
    }
    return info != NULL;
}

uint32_t info_address() {
    return (uint64_t) info;
}

void info_add_options(const char* options) {
    start_tag(TAG_OPTIONS);
    add(options, strlen(options) + 1);
    end_tag();
}

bool info_add_file(const struct LoadedFile* file, const char* name) {
    if (!has_room(strlen(name) + 1)) {
        return false;
    }
    start_tag(TAG_FILE);
    add32((uint64_t) file->data);
    add32((uint64_t) file->data + file->size);
    add(name, strlen(name) + 1);
    end_tag();
    return true;
}

void info_add_sections(const void* sections, uint32_t count, uint32_t section_size, uint32_t names) {
    if (has_room(count * section_size)) {
        start_tag(TAG_SECTIONS);
        add32(count);
        add32(section_size);
        add32(names);
        add(sections, count * section_size);
        end_tag();
    }
}

void info_add_acpi(const void* pointer, bool is_new) {
    if (has_room(ACPI_NEW_SIZE)) {
        start_tag(is_new ? TAG_ACPI_NEW : TAG_ACPI_OLD);
        add(pointer, is_new ? ACPI_NEW_SIZE : ACPI_OLD_SIZE);
        end_tag();
    }
}

void info_add_screen(uint64_t address, uint32_t width, uint32_t height, uint32_t row_length) {
    static const uint8_t pixels[] = { 32, 1, 0, 0, 16, 8, 8, 8, 0, 8 }; // bits, kind, then where red, green and blue are

    start_tag(TAG_SCREEN);
    add64(address);
    add32(row_length * 4);
    add32(width);
    add32(height);
    add(pixels, sizeof(pixels));
    end_tag();
}

static uint32_t count_pixels(uint32_t size) {
    return (size & 0xFFFF) * (size >> 16);
}

void info_add_screen_size(uint32_t size) {
    int place = 0;

    while (place < num_sizes && sizes[place] != size && count_pixels(sizes[place]) <= count_pixels(size)) {
        place++;
    }
    if (place == GRAPHICS_MOST_SIZES || (place < num_sizes && sizes[place] == size)) {
        return;
    }
    num_sizes += num_sizes < GRAPHICS_MOST_SIZES;
    for (int i = num_sizes - 1; i > place; i--) {
        sizes[i] = sizes[i - 1];
    }
    sizes[place] = size;
}

void info_finish_screen() {
    if (has_room(sizeof(sizes))) {
        start_tag(TAG_SCREEN_SIZES);
        add(sizes, num_sizes * sizeof(sizes[0]));
        end_tag();
    }
}

void info_add_memory(uint64_t start, uint64_t size, uint32_t kind) {
    if (memory_kind == 0) {
        start_tag(TAG_MEMORY);
        add32(24); // the size of each
        add32(0);
    } else if (start == memory_end && kind == memory_kind) {
        // UEFI has hundreds of small parts, so put them together
        uint64_t old;

        memcpy(&old, info + memory_place, sizeof(old));
        old += size;
        memcpy(info + memory_place, &old, sizeof(old));
        memory_end += size;
        return;
    }
    if (length + 64 > INFO_SIZE) {
        return;
    }
    add64(start);
    memory_place = length;
    add64(size);
    add32(kind);
    add32(0);
    memory_end = start + size;
    memory_kind = kind;
}

void info_finish() {
    end_tag();
    start_tag(TAG_END);
    end_tag();
    memcpy(info, &length, sizeof(length));
}
