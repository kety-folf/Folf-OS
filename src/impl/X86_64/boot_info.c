#include "boot_info.h"
#include "pages.h"
#include "string.h"

#include <stddef.h>

#define TAG_END 0
#define TAG_OPTIONS 1
#define TAG_FILE 3
#define TAG_MEMORY 6
#define TAG_SCREEN 8
#define TAG_SECTIONS 9
#define TAG_ACPI_OLD 14
#define TAG_ACPI_NEW 15
#define TAG_SCREEN_SIZES 0x666C6F46 // our own. Others ignore what they don't know.

#define SCREEN_IS_COLOR 1 // and not text, for example

#define MEMORY_IS_RAM 1
#define SECTION_SYMBOLS 2
#define SYMBOL_ANY 0
#define SYMBOL_FUNCTION 2

// setup_page_tables in main.asm makes the first 4 GB usable
#define MEMORY_LIMIT 0x100000000

struct Tag {
    uint32_t type;
    uint32_t size;
};

struct OptionsTag {
    struct Tag tag;
    char text[];
};

struct FileTag {
    struct Tag tag;
    uint32_t start;
    uint32_t end;
    char name[];
};

struct MemoryPart {
    uint64_t start;
    uint64_t size;
    uint32_t type;
    uint32_t reserved;
};

struct MemoryTag {
    struct Tag tag;
    uint32_t part_size;
    uint32_t version;
    uint8_t parts[];
};

struct ScreenTag {
    struct Tag tag;
    uint64_t address;
    uint32_t row_bytes;
    uint32_t width;
    uint32_t height;
    uint8_t bits;
    uint8_t kind;
    uint16_t reserved;
    uint8_t red_place;
    uint8_t red_size;
    uint8_t green_place;
    uint8_t green_size;
    uint8_t blue_place;
    uint8_t blue_size;
} __attribute__((packed));

// The sections of kernel.bin, in the ELF format.
struct Section {
    uint32_t name;
    uint32_t type;
    uint64_t flags;
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t extra;
    uint64_t alignment;
    uint64_t entry_size;
};

struct Symbol {
    uint32_t name;
    uint8_t type;
    uint8_t visibility;
    uint16_t section;
    uint64_t address;
    uint64_t size;
};

struct SectionsTag {
    struct Tag tag;
    uint32_t count;
    uint32_t section_size;
    uint32_t names;
    uint8_t sections[];
} __attribute__((packed));

// where grub.cfg gets programs from
static const char program_folder[] = "/boot/programs/";

static uint64_t info = 0;

void boot_info_init(uint64_t address) {
    info = address < MEMORY_LIMIT ? address : 0;
}

void boot_info_move() {
    uint32_t size = info != 0 ? *(const uint32_t*) info : 0;
    void* copy = size != 0 ? pages_alloc_low((size + PAGE_SIZE - 1) / PAGE_SIZE) : NULL;

    if (copy != NULL) {
        memcpy(copy, (const void*) info, size);
        info = (uint64_t) copy;
    }
}

// Get the tag after this one, or the first if given NULL. NULL at the end.
static const struct Tag* next_tag(const struct Tag* tag) {
    if (info == 0) {
        return NULL;
    }

    if (tag == NULL) {
        tag = (const struct Tag*) (info + 8);
    } else {
        // tags start at multiples of 8
        tag = (const struct Tag*) (((uint64_t) tag + tag->size + 7) & ~7ull);
    }

    uint32_t total_size = *(const uint32_t*) info;
    if ((uint64_t) tag + sizeof(*tag) > info + total_size || tag->type == TAG_END || tag->size < sizeof(*tag)) {
        return NULL;
    }

    return tag;
}

static bool has_word(const char* text, const char* word) {
    size_t length = strlen(word);

    while (*text != '\0') {
        size_t end = 0;

        while (text[end] != '\0' && text[end] != ' ') {
            end++;
        }
        if (end == length && memcmp(text, word, length) == 0) {
            return true;
        }
        text += text[end] == ' ' ? end + 1 : end;
    }

    return false;
}

bool boot_info_has_option(const char* option) {
    for (const struct Tag* tag = next_tag(NULL); tag != NULL; tag = next_tag(tag)) {
        if (tag->type == TAG_OPTIONS && has_word(((const struct OptionsTag*) tag)->text, option)) {
            return true;
        }
    }

    return false;
}

bool boot_info_find_file(const char* name, struct BootFile* file) {
    for (const struct Tag* tag = next_tag(NULL); tag != NULL; tag = next_tag(tag)) {
        const struct FileTag* found = (const struct FileTag*) tag;

        if (tag->type == TAG_FILE && strcmp(found->name, name) == 0 && found->end > found->start) {
            file->data = (const uint8_t*) (uint64_t) found->start;
            file->size = found->end - found->start;
            return true;
        }
    }

    return false;
}

static const struct Tag* find_tag(uint32_t type) {
    const struct Tag* tag = next_tag(NULL);

    while (tag != NULL && tag->type != type) {
        tag = next_tag(tag);
    }

    return tag;
}

void boot_info_each_ram(void (*function)(uint64_t start, uint64_t end)) {
    const struct MemoryTag* tag = (const struct MemoryTag*) find_tag(TAG_MEMORY);

    if (tag == NULL || tag->part_size < sizeof(struct MemoryPart)) {
        return;
    }

    uint32_t size = tag->tag.size - sizeof(*tag);
    for (uint32_t i = 0; i + tag->part_size <= size; i += tag->part_size) {
        const struct MemoryPart* part = (const struct MemoryPart*) (tag->parts + i);

        if (part->type == MEMORY_IS_RAM && part->start + part->size > part->start) {
            function(part->start, part->start + part->size);
        }
    }
}

// Copy a section's details. The list isn't aligned, so don't use it directly.
static bool get_section(uint32_t number, struct Section* section) {
    const struct SectionsTag* tag = (const struct SectionsTag*) find_tag(TAG_SECTIONS);

    if (tag == NULL || number >= tag->count || tag->section_size < sizeof(*section)) {
        return false;
    }

    memcpy(section, tag->sections + number * tag->section_size, sizeof(*section));
    return true;
}

void boot_info_each_used(void (*function)(uint64_t start, uint64_t end)) {
    if (info != 0) {
        function(info, info + *(const uint32_t*) info);
    }

    for (const struct Tag* tag = next_tag(NULL); tag != NULL; tag = next_tag(tag)) {
        if (tag->type == TAG_FILE) {
            const struct FileTag* file = (const struct FileTag*) tag;
            function(file->start, file->end);
        }
    }

    struct Section section;
    for (uint32_t i = 0; get_section(i, &section); i++) {
        if (section.address != 0) {
            function(section.address, section.address + section.size);
        }
    }
}

const char* boot_info_find_function(uint64_t address, uint64_t* offset) {
    struct Section symbols;
    struct Section names;
    struct Symbol best = { 0 };

    for (uint32_t i = 0; ; i++) {
        if (!get_section(i, &symbols)) {
            return NULL;
        }
        if (symbols.type == SECTION_SYMBOLS) {
            break;
        }
    }
    if (!get_section(symbols.link, &names) || symbols.address == 0 || names.address == 0) {
        return NULL;
    }
    if (symbols.address + symbols.size > MEMORY_LIMIT || names.address + names.size > MEMORY_LIMIT) {
        return NULL;
    }

    // the last one that starts before the address
    const struct Symbol* list = (const struct Symbol*) symbols.address;
    for (uint64_t i = 0; i < symbols.size / sizeof(*list); i++) {
        uint8_t type = list[i].type & 15;

        if ((type == SYMBOL_ANY || type == SYMBOL_FUNCTION) && list[i].section != 0
            && list[i].address <= address && list[i].address >= best.address && list[i].name < names.size) {
            best = list[i];
        }
    }

    if (best.name == 0) {
        return NULL;
    }
    *offset = address - best.address;
    return (const char*) names.address + best.name;
}

bool boot_info_next_program(uint32_t* index, const char** name, struct BootFile* file) {
    size_t folder_length = strlen(program_folder);
    uint32_t position = 0;

    for (const struct Tag* tag = next_tag(NULL); tag != NULL; tag = next_tag(tag)) {
        const struct FileTag* found = (const struct FileTag*) tag;

        if (tag->type != TAG_FILE || strlen(found->name) <= folder_length
            || memcmp(found->name, program_folder, folder_length) != 0 || found->end <= found->start) {
            continue;
        }

        if (position++ == *index) {
            (*index)++;
            *name = found->name + folder_length;
            file->data = (const uint8_t*) (uint64_t) found->start;
            file->size = found->end - found->start;
            return true;
        }
    }

    return false;
}

bool boot_info_get_screen(struct Graphics* graphics) {
    const struct ScreenTag* tag = (const struct ScreenTag*) find_tag(TAG_SCREEN);

    if (tag == NULL || tag->tag.size < sizeof(*tag) || tag->kind != SCREEN_IS_COLOR || tag->bits != 32
        || tag->red_place != 16 || tag->green_place != 8 || tag->blue_place != 0 || tag->address == 0
        || tag->row_bytes % 4 != 0 || tag->row_bytes / 4 < tag->width) {
        return false;
    }
    if (graphics != NULL) {
        *graphics = (struct Graphics) { (uint32_t*) tag->address, tag->width, tag->height, tag->row_bytes / 4 };
    }
    return true;
}

int boot_info_get_screen_sizes(uint32_t sizes[GRAPHICS_MOST_SIZES]) {
    const struct Tag* tag = find_tag(TAG_SCREEN_SIZES);
    uint32_t count = tag != NULL ? (tag->size - sizeof(*tag)) / sizeof(sizes[0]) : 0;

    count = count < GRAPHICS_MOST_SIZES ? count : GRAPHICS_MOST_SIZES;
    memcpy(sizes, tag + 1, count * sizeof(sizes[0]));
    return count;
}

const void* boot_info_acpi() {
    const struct Tag* tag = find_tag(TAG_ACPI_NEW);

    if (tag == NULL) {
        tag = find_tag(TAG_ACPI_OLD);
    }
    return tag != NULL ? tag + 1 : NULL;
}
