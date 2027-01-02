#include "shared_memory.h"
#include "memory.h"
#include "pages.h"
#include "program.h"
#include "string.h"
#include "user_memory.h"

// Real memory is found in two ways: by its address, for what is in the tables of a program,
// and by its number in the shared memory. So each page is in two lists out of many.

#define NUM_LISTS 1024

struct SharedPage {
    struct SharedPage* next_address; // with almost the same address
    struct SharedPage* next_number;
    struct SharedPage* next; // of the same memory
    struct SharedMemory* memory;
    uint64_t address;
    uint64_t number;
    uint32_t users;
    bool can_change; // some program can write to it, or could before
};

struct SharedMemory {
    struct SharedMemory* next;
    struct SharedFile* file; // or NULL
    struct SharedPage* pages;
    uint32_t keepers;
    uint64_t users; // of all pages
};

static struct SharedPage* by_address[NUM_LISTS];
static struct SharedPage* by_number[NUM_LISTS];
static struct SharedMemory* memories = NULL;
static bool is_cleaning_needed = false;

static struct SharedPage** address_list(uint64_t address) {
    return &by_address[address / PAGE_SIZE % NUM_LISTS];
}

static struct SharedPage** number_list(const struct SharedMemory* memory, uint64_t number) {
    return &by_number[((uint64_t) memory / 64 + number) % NUM_LISTS];
}

static struct SharedPage* find_address(uint64_t address) {
    struct SharedPage* page = *address_list(address);

    while (page != NULL && page->address != address) {
        page = page->next_address;
    }
    return page;
}

static struct SharedPage* find_number(const struct SharedMemory* memory, uint64_t number) {
    struct SharedPage* page = *number_list(memory, number);

    while (page != NULL && (page->memory != memory || page->number != number)) {
        page = page->next_number;
    }
    return page;
}

static struct SharedMemory* find_file(const struct SharedFile* file) {
    struct SharedMemory* memory = memories;

    while (memory != NULL && memory->file != file) {
        memory = memory->next;
    }
    return memory;
}

// ---- Making and freeing ----

struct SharedMemory* shared_memory_new() {
    struct SharedMemory* memory = memory_alloc(sizeof(*memory));

    if (memory != NULL) {
        memory->keepers = 1;
        memory->next = memories;
        memories = memory;
    }
    return memory;
}

struct SharedMemory* shared_memory_of_file(struct SharedFile* file) {
    struct SharedMemory* memory = find_file(file);

    if (memory != NULL) {
        memory->keepers++;
        return memory;
    }
    memory = shared_memory_new();
    if (memory != NULL) {
        memory->file = shared_file_open_again(file);
    }
    return memory;
}

void shared_memory_keep(struct SharedMemory* memory) {
    memory->keepers++;
}

void shared_memory_release(struct SharedMemory* memory) {
    memory->keepers--;
    is_cleaning_needed = true;
}

static void free_page(struct SharedPage* page) {
    struct SharedPage** place = address_list(page->address);

    while (*place != page) {
        place = &(*place)->next_address;
    }
    *place = page->next_address;
    place = number_list(page->memory, page->number);
    while (*place != page) {
        place = &(*place)->next_number;
    }
    *place = page->next_number;
    pages_free((void*) page->address, 1);
    memory_free(page);
}

static enum FatResult save(struct SharedMemory* memory) {
    uint8_t* old = memory_alloc(PAGE_SIZE);
    enum FatResult result = old != NULL ? FAT_OK : FAT_DEVICE_ERROR;

    for (struct SharedPage* page = memory->pages; page != NULL && old != NULL; page = page->next) {
        uint64_t position = page->number * PAGE_SIZE;
        uint64_t size = shared_file_size(memory->file);
        const uint8_t* data = user_memory_reach(page->address);
        uint32_t done;

        if (!page->can_change || position >= size) {
            continue; // what is after the end never gets to the file
        }
        size = size - position < PAGE_SIZE ? size - position : PAGE_SIZE;
        enum FatResult problem = shared_file_read(memory->file, position, old, size, &done);
        if (problem == FAT_OK && memcmp(old, data, size) != 0) {
            problem = shared_file_write(memory->file, position, data, size, &done);
        }
        result = problem != FAT_OK ? problem : result;
    }
    memory_free(old);
    return result;
}

void shared_memory_clean() {
    if (!is_cleaning_needed) {
        return;
    }
    is_cleaning_needed = false;

    struct SharedMemory** place = &memories;
    while (*place != NULL) {
        struct SharedMemory* memory = *place;

        if (memory->keepers > 0 || memory->users > 0) {
            place = &memory->next;
            continue;
        }
        if (memory->file != NULL) {
            save(memory); // nobody is left who could be told about a problem
        }
        *place = memory->next;
        while (memory->pages != NULL) {
            struct SharedPage* page = memory->pages;

            memory->pages = page->next;
            free_page(page);
        }
        if (memory->file != NULL) {
            shared_file_close(memory->file);
        }
        memory_free(memory);
    }
}

// ---- Pages ----

uint64_t shared_memory_get_page(struct SharedMemory* memory, uint64_t number, bool can_write) {
    struct SharedPage* page = find_number(memory, number);

    if (page != NULL) {
        page->can_change |= can_write;
        return page->address;
    }

    page = memory_alloc(sizeof(*page));
    void* address = page != NULL ? pages_alloc_for_program(PROGRAM_KEEP_FREE_PAGES) : NULL;
    uint32_t done;

    if (address == NULL) {
        memory_free(page);
        return 0;
    }
    uint8_t* data = user_memory_reach((uint64_t) address);
    memset(data, 0, PAGE_SIZE);
    if (memory->file != NULL && shared_file_read(memory->file, number * PAGE_SIZE, data, PAGE_SIZE, &done) != FAT_OK) {
        pages_free(address, 1);
        memory_free(page);
        return 0;
    }

    *page = (struct SharedPage) {
        .next_address = *address_list((uint64_t) address),
        .next_number = *number_list(memory, number),
        .next = memory->pages,
        .memory = memory, .address = (uint64_t) address, .number = number, .can_change = can_write,
    };
    *address_list(page->address) = page;
    *number_list(memory, number) = page;
    memory->pages = page;
    return page->address;
}

void shared_memory_add_user(uint64_t address) {
    struct SharedPage* page = find_address(address);

    page->users++;
    page->memory->users++;
}

void shared_memory_remove_user(uint64_t address) {
    struct SharedPage* page = find_address(address);

    page->users--;
    if (--page->memory->users == 0) {
        is_cleaning_needed = true;
    }
}

void shared_memory_will_change(uint64_t address) {
    find_address(address)->can_change = true;
}

uint32_t shared_memory_users(uint64_t address) {
    const struct SharedPage* page = find_address(address);

    return page != NULL ? page->users : 0;
}

struct SharedMemory* shared_memory_find(uint64_t address, uint64_t* number) {
    const struct SharedPage* page = find_address(address);

    if (page == NULL) {
        return NULL;
    }
    *number = page->number;
    return page->memory;
}

// ---- Files ----

enum FatResult shared_memory_save(struct SharedFile* file) {
    struct SharedMemory* memory = find_file(file);

    return memory != NULL ? save(memory) : FAT_OK;
}

enum FatResult shared_memory_save_all(struct SharedMemory* memory) {
    enum FatResult result = memory->file != NULL ? save(memory) : FAT_OK;
    enum FatResult problem = memory->file != NULL ? shared_file_save_now(memory->file) : FAT_OK;

    return result != FAT_OK ? result : problem;
}

bool shared_memory_is_file(const struct SharedMemory* memory) {
    return memory->file != NULL;
}

// Copy between the pages of a file and data. For reading, data was read from the disk already.
static void copy(const struct SharedFile* file, uint64_t position, uint8_t* to, const uint8_t* from, uint64_t size) {
    const struct SharedMemory* memory = find_file(file);

    for (uint64_t done = 0; memory != NULL && done < size;) {
        uint64_t offset = (position + done) % PAGE_SIZE;
        uint64_t length = PAGE_SIZE - offset < size - done ? PAGE_SIZE - offset : size - done;
        const struct SharedPage* page = find_number(memory, (position + done) / PAGE_SIZE);

        if (page != NULL) {
            uint8_t* data = user_memory_reach(page->address) + offset;

            memcpy(to != NULL ? to + done : data, to != NULL ? data : from + done, length);
        }
        done += length;
    }
}

void shared_memory_read(const struct SharedFile* file, uint64_t position, uint8_t* data, uint64_t size) {
    copy(file, position, data, NULL, size);
}

void shared_memory_write(const struct SharedFile* file, uint64_t position, const uint8_t* data, uint64_t size) {
    copy(file, position, NULL, data, size);
}

void shared_memory_cut(const struct SharedFile* file, uint64_t size) {
    const struct SharedMemory* memory = find_file(file);

    for (struct SharedPage* page = memory != NULL ? memory->pages : NULL; page != NULL; page = page->next) {
        uint64_t start = page->number * PAGE_SIZE;

        if (start + PAGE_SIZE > size) {
            uint64_t keep = start < size ? size - start : 0;

            memset(user_memory_reach(page->address) + keep, 0, PAGE_SIZE - keep);
        }
    }
}
