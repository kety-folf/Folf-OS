#include "elf.h"
#include "string.h"

#define TYPE_PROGRAM 2
#define TYPE_MOVABLE 3
#define MACHINE_X86_64 62
#define PART_LOAD 1
#define PART_LOADER 3
#define PART_CAN_RUN 1
#define PART_CAN_WRITE 2

struct Header {
    uint8_t magic[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t start;
    uint64_t parts_offset;
    uint64_t sections_offset;
    uint32_t flags;
    uint16_t header_size;
    uint16_t part_size;
    uint16_t num_parts;
    uint16_t section_size;
    uint16_t num_sections;
    uint16_t names_section;
};

struct PartHeader {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t address;
    uint64_t physical_address;
    uint64_t data_size;
    uint64_t size;
    uint64_t alignment;
};

// These copy the details, since a file's parts may not be aligned.
static struct Header get_header(const uint8_t* file) {
    struct Header header;
    memcpy(&header, file, sizeof(header));
    return header;
}

static struct PartHeader get_part(const uint8_t* file, const struct Header* header, uint32_t index) {
    struct PartHeader part;
    memcpy(&part, file + header->parts_offset + index * sizeof(part), sizeof(part));
    return part;
}

bool elf_check(const uint8_t* file, uint64_t size, bool is_movable, uint64_t lowest, uint64_t highest, uint64_t* start) {
    // 64-bit, smallest byte first, version 1
    static const uint8_t magic[7] = { 0x7F, 'E', 'L', 'F', 2, 1, 1 };

    if (size < sizeof(struct Header) || memcmp(file, magic, sizeof(magic)) != 0) {
        return false;
    }

    struct Header header = get_header(file);
    if (header.type != (is_movable ? TYPE_MOVABLE : TYPE_PROGRAM) || header.machine != MACHINE_X86_64 || header.part_size != sizeof(struct PartHeader)) {
        return false;
    }
    if (header.parts_offset > size || header.num_parts > (size - header.parts_offset) / sizeof(struct PartHeader)) {
        return false;
    }

    bool found_start = false;
    for (uint32_t i = 0; i < header.num_parts; i++) {
        struct PartHeader part = get_part(file, &header, i);

        if (part.type != PART_LOAD) {
            continue;
        }
        if (part.offset > size || part.data_size > size - part.offset || part.data_size > part.size) {
            return false;
        }
        if (part.address < lowest || part.address > highest || part.size > highest - part.address) {
            return false;
        }
        if ((part.flags & PART_CAN_RUN) && header.start >= part.address && header.start - part.address < part.size) {
            found_start = true;
        }
    }

    *start = header.start;
    return found_start;
}

bool elf_next_part(const uint8_t* file, uint32_t* index, struct ElfPart* part) {
    struct Header header = get_header(file);

    while (*index < header.num_parts) {
        struct PartHeader found = get_part(file, &header, (*index)++);

        if (found.type == PART_LOAD && found.size > 0) {
            part->address = found.address;
            part->size = found.size;
            part->data = file + found.offset;
            part->data_size = found.data_size;
            part->can_write = found.flags & PART_CAN_WRITE;
            part->can_run = found.flags & PART_CAN_RUN;
            return true;
        }
    }

    return false;
}

bool elf_needs_loader(const uint8_t* file, uint64_t size, const char** path) {
    struct Header header = get_header(file);

    *path = NULL;
    for (uint32_t i = 0; i < header.num_parts; i++) {
        struct PartHeader part = get_part(file, &header, i);

        if (part.type == PART_LOADER) {
            bool is_inside = part.data_size > 0 && part.offset <= size && part.data_size <= size - part.offset;
            if (is_inside && file[part.offset + part.data_size - 1] == '\0') {
                *path = (const char*) file + part.offset;
            }
            return true;
        }
    }

    return false;
}

uint64_t elf_find_part_list(const uint8_t* file, uint32_t* count) {
    struct Header header = get_header(file);
    uint64_t size = header.num_parts * sizeof(struct PartHeader);

    *count = header.num_parts;
    for (uint32_t i = 0; i < header.num_parts; i++) {
        struct PartHeader part = get_part(file, &header, i);

        if (part.type == PART_LOAD && header.parts_offset >= part.offset && size <= part.data_size
            && header.parts_offset - part.offset <= part.data_size - size) {
            return part.address + (header.parts_offset - part.offset);
        }
    }

    return 0;
}
