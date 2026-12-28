#include "boot_info.h"
#include "string.h"

#include <stddef.h>

#define TAG_END 0
#define TAG_OPTIONS 1
#define TAG_FILE 3

// setup_page_tables in main.asm makes the first 1 GB usable
#define MEMORY_LIMIT 0x40000000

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

static uint64_t info = 0;

void boot_info_init(uint64_t address) {
    info = address < MEMORY_LIMIT ? address : 0;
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

bool boot_info_has_option(const char* option) {
    for (const struct Tag* tag = next_tag(NULL); tag != NULL; tag = next_tag(tag)) {
        if (tag->type == TAG_OPTIONS && strcmp(((const struct OptionsTag*) tag)->text, option) == 0) {
            return true;
        }
    }

    return false;
}

bool boot_info_find_file(const char* name, struct BootFile* file) {
    for (const struct Tag* tag = next_tag(NULL); tag != NULL; tag = next_tag(tag)) {
        const struct FileTag* found = (const struct FileTag*) tag;

        if (tag->type == TAG_FILE && strcmp(found->name, name) == 0 && found->end > found->start && found->end <= MEMORY_LIMIT) {
            file->data = (const uint8_t*) (uint64_t) found->start;
            file->size = found->end - found->start;
            return true;
        }
    }

    return false;
}
