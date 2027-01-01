#include "kernel_file.h"
#include "memory_map.h"
#include "string.h"

#include <stddef.h>

#define MAX_PARTS 8
#define MAX_SECTIONS 64
#define PAGE_SIZE 4096
#define PART_IN_MEMORY 1
#define SECTION_SYMBOLS 2
#define SECTION_TEXTS 3

struct ElfHeader {
    uint8_t magic[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t parts_offset;
    uint64_t sections_offset;
    uint32_t flags;
    uint16_t header_size;
    uint16_t part_size;
    uint16_t num_parts;
    uint16_t section_size;
    uint16_t num_sections;
    uint16_t names;
};

struct ElfPart {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t virtual_address;
    uint64_t address;
    uint64_t file_size;
    uint64_t memory_size;
    uint64_t alignment;
};

struct ElfSection {
    uint32_t name;
    uint32_t type;
    uint64_t flags;
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint64_t rest[3];
};

// What enter.asm copies
struct Copy {
    uint32_t from;
    uint32_t to;
    uint32_t size;
    uint32_t memory_size;
};

extern const uint8_t enter_kernel[];
extern const uint8_t enter_kernel_end[];

static uint8_t* code; // a page for enter.asm, with the list after it
static struct Copy copies[MAX_PARTS + 1];
static uint32_t entry;
static uint32_t kernel_end;

bool kernel_file_init() {
    code = memory_take_for_code(2 * PAGE_SIZE);
    return code != NULL;
}

static bool is_inside(const struct LoadedFile* file, uint64_t offset, uint64_t size) {
    return offset <= file->size && size <= file->size - offset;
}

static bool read_parts(const struct LoadedFile* file, const struct ElfHeader* header) {
    int count = 0;

    kernel_end = 0;
    for (int i = 0; i < header->num_parts; i++) {
        struct ElfPart part;

        memcpy(&part, file->data + header->parts_offset + i * sizeof(part), sizeof(part));
        if (part.type != PART_IN_MEMORY || part.memory_size == 0) {
            continue;
        }
        if (count == MAX_PARTS || !is_inside(file, part.offset, part.file_size) || part.file_size > part.memory_size
            || part.address < KERNEL_START || part.address >= KERNEL_MOST_END || part.memory_size > KERNEL_MOST_END - part.address) {
            return false;
        }
        copies[count++] = (struct Copy) { (uint64_t) file->data + part.offset, part.address, part.file_size, part.memory_size };
        if (part.address + part.memory_size > kernel_end) {
            kernel_end = part.address + part.memory_size;
        }
    }
    copies[count].memory_size = 0;
    return count > 0;
}

// The kernel shows the names of functions when it crashes. They are not among the parts
// that go into memory, so say where they are in the file.
static bool add_sections(const struct LoadedFile* file, const struct ElfHeader* header) {
    static struct ElfSection sections[MAX_SECTIONS];

    if (header->section_size != sizeof(sections[0]) || header->num_sections > MAX_SECTIONS
        || !is_inside(file, header->sections_offset, header->num_sections * sizeof(sections[0]))) {
        return false;
    }
    memcpy(sections, file->data + header->sections_offset, header->num_sections * sizeof(sections[0]));
    for (int i = 0; i < header->num_sections; i++) {
        struct ElfSection* section = &sections[i];

        if (section->address == 0 && (section->type == SECTION_SYMBOLS || section->type == SECTION_TEXTS)) {
            if (!is_inside(file, section->offset, section->size)) {
                return false;
            }
            section->address = (uint64_t) file->data + section->offset;
        }
    }
    info_add_sections(sections, header->num_sections, sizeof(sections[0]), header->names);
    return true;
}

bool kernel_file_read(const struct LoadedFile* file) {
    static const uint8_t magic[] = { 0x7F, 'E', 'L', 'F', 2, 1 }; // 64 bits
    struct ElfHeader header;

    if (file->size < sizeof(header)) {
        return false;
    }
    memcpy(&header, file->data, sizeof(header));
    if (memcmp(header.magic, magic, sizeof(magic)) != 0 || header.machine != 0x3E || header.part_size != sizeof(struct ElfPart)
        || !is_inside(file, header.parts_offset, header.num_parts * sizeof(struct ElfPart)) || !read_parts(file, &header)
        || header.entry < KERNEL_START || header.entry >= kernel_end) {
        return false;
    }
    entry = header.entry;
    return add_sections(file, &header);
}

bool kernel_file_has_room() {
    return memory_is_usable(KERNEL_START, (kernel_end + PAGE_SIZE - 1ull) / PAGE_SIZE * PAGE_SIZE);
}

void kernel_file_start() {
    uint8_t* list = code + PAGE_SIZE;

    memcpy(code, enter_kernel, enter_kernel_end - enter_kernel);
    memcpy(list, copies, sizeof(copies));
    ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t)) code)((uint64_t) code, (uint64_t) list, info_address(), entry);
    __builtin_unreachable();
}
