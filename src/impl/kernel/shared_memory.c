#include "shared_memory.h"
#include "memory.h"
#include "pages.h"
#include "program.h"
#include "string.h"
#include "swap.h"
#include "tasks.h"
#include "user_memory.h"

// Real memory is found in two ways: by its address, for what is in the tables of a program,
// and by its number in the shared memory. So each page is in two lists out of many.

#define NUM_LISTS 4096
#define LOADED_AT_ONCE 8 // pages
#define BACK_AT_ONCE 256

struct SharedPage {
    struct SharedPage* next_address; // with almost the same address
    struct SharedPage* next_number;
    struct SharedPage* next; // of the same memory
    struct SharedMemory* memory;
    uint64_t address; // or 0 if it is in the swap file
    uint64_t number;
    uint32_t users;
    uint32_t near_users; // those that have it in their tables
    uint32_t place; // in the swap file
    bool can_change; // some program can write to it, or could before
};

// Which file something was read from
struct LoadedFile {
    const struct FatVolume* volume;
    uint32_t drive; // its number
    struct FatEntry entry;
};

struct SharedMemory {
    struct SharedMemory* next;
    struct SharedFile* file; // or NULL
    struct LoadedFile* loaded; // or NULL, also if that file has changed since
    bool is_loaded; // and this stays
    struct SharedPage* pages;
    uint32_t keepers;
    uint64_t users; // of all pages
};

static struct SharedPage* by_address[NUM_LISTS];
static struct SharedPage* by_number[NUM_LISTS];
static struct SharedMemory* memories = NULL;
static bool is_cleaning_needed = false;
static const struct SharedPage* last_page = NULL; // that someone is about to use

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

// This file isn't the same any more. Programs that have loaded it keep what they have.
static void forget_loaded(const struct FatVolume* volume, const struct FatEntry* entry) {
    for (struct SharedMemory* memory = memories; memory != NULL; memory = memory->next) {
        if (memory->loaded != NULL && memory->loaded->volume == volume && fat_is_same(&memory->loaded->entry, entry)) {
            memory_free(memory->loaded);
            memory->loaded = NULL;
        }
    }
}

static void forget_changed(const struct SharedFile* file) {
    forget_loaded(&shared_file_drive(file)->volume, shared_file_entry(file));
}

struct SharedMemory* shared_memory_of_loaded(struct SharedFile* file) {
    const struct Drive* drive = shared_file_drive(file);
    const struct FatEntry* entry = shared_file_entry(file);

    fat_use_place_listener(forget_loaded);
    shared_files_use_listener(forget_changed);
    if (shared_file_is_removed(file) || find_file(file) != NULL) {
        return NULL; // another file could be in its place, or programs are changing it
    }
    for (struct SharedMemory* memory = memories; memory != NULL; memory = memory->next) {
        if (memory->loaded != NULL && memory->loaded->drive == drive->id && fat_is_same(&memory->loaded->entry, entry)) {
            memory->keepers++;
            return memory;
        }
    }

    struct LoadedFile* loaded = memory_alloc(sizeof(*loaded));
    struct SharedMemory* memory = loaded != NULL ? shared_memory_new() : NULL;
    if (memory == NULL) {
        memory_free(loaded);
        return NULL;
    }
    *loaded = (struct LoadedFile) { .volume = &drive->volume, .drive = drive->id, .entry = *entry };
    memory->loaded = loaded;
    memory->is_loaded = true;
    return memory;
}

void shared_memory_keep(struct SharedMemory* memory) {
    memory->keepers++;
}

void shared_memory_release(struct SharedMemory* memory) {
    memory->keepers--;
    is_cleaning_needed = true;
}

static void remove_address(struct SharedPage* page) {
    struct SharedPage** place = address_list(page->address);

    while (*place != page) {
        place = &(*place)->next_address;
    }
    *place = page->next_address;
    pages_free((void*) page->address, 1);
    page->address = 0;
}

static void add_address(struct SharedPage* page, uint64_t address) {
    page->address = address;
    page->next_address = *address_list(address);
    *address_list(address) = page;
}

static void free_page(struct SharedPage* page) {
    struct SharedPage** place = number_list(page->memory, page->number);

    while (*place != page) {
        place = &(*place)->next_number;
    }
    *place = page->next_number;
    if (page->address != 0) {
        remove_address(page);
    } else {
        swap_give_back(page->place);
    }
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
        memory_free(memory->loaded);
        memory_free(memory);
    }
}

// ---- Pages ----

// Add a page with nothing in it. NULL if there is no memory left.
static struct SharedPage* add_page(struct SharedMemory* memory, uint64_t number) {
    struct SharedPage* page = memory_alloc(sizeof(*page));
    void* address = page != NULL ? user_memory_take_page() : NULL;

    if (address == NULL) {
        memory_free(page);
        return NULL;
    }
    memset(user_memory_reach((uint64_t) address), 0, PAGE_SIZE);
    *page = (struct SharedPage) {
        .next_number = *number_list(memory, number),
        .next = memory->pages,
        .memory = memory, .number = number,
    };
    add_address(page, (uint64_t) address);
    *number_list(memory, number) = page;
    memory->pages = page;
    last_page = page;
    return page;
}

bool shared_memory_get_back(struct SharedPage** pages, int count) {
    void* addresses[SWAP_MOST_AT_ONCE];
    uint32_t first = pages[0]->place;
    int done = 1;

    if (pages[0]->address != 0) {
        return true;
    }
    addresses[0] = user_memory_take_page_back();
    if (addresses[0] == NULL) {
        return false;
    }
    while (done < count && done < SWAP_MOST_AT_ONCE && pages[done]->address == 0 && pages[done]->place == first + done && user_memory_has_room_back()) {
        addresses[done] = user_memory_take_page_back();
        if (addresses[done] == NULL) {
            break;
        }
        done++;
    }
    bool is_read = swap_read(first, done);
    for (int i = 0; i < done; i++) {
        if (is_read) {
            memcpy(user_memory_reach((uint64_t) addresses[i]), swap_buffer() + i * PAGE_SIZE, PAGE_SIZE);
            swap_give_back(first + i);
            add_address(pages[i], (uint64_t) addresses[i]);
        } else {
            pages_free(addresses[i], 1);
        }
    }
    return is_read;
}

struct SharedPage* shared_memory_find_away(struct SharedMemory* memory, uint64_t number) {
    struct SharedPage* page = memory->is_loaded ? find_number(memory, number) : NULL;

    return page != NULL && page->address == 0 ? page : NULL;
}

uint64_t shared_memory_get_page(struct SharedMemory* memory, uint64_t number, bool can_write) {
    struct SharedPage* page = find_number(memory, number);
    uint32_t done;

    if (page == NULL) {
        page = add_page(memory, number);
        if (page == NULL) {
            return 0;
        }
        if (memory->file != NULL && shared_file_read(memory->file, number * PAGE_SIZE, user_memory_reach(page->address), PAGE_SIZE, &done) != FAT_OK) {
            memory->pages = page->next; // it was just put there
            free_page(page);
            return 0;
        }
    }
    if (!shared_memory_get_back(&page, 1)) {
        return 0;
    }
    last_page = page;
    page->can_change |= can_write;
    return page->address;
}

bool shared_memory_load(struct SharedMemory* memory, struct SharedFile* file, uint64_t first, uint64_t count) {
    uint8_t* data = memory_alloc(LOADED_AT_ONCE * PAGE_SIZE);
    bool is_fine = data != NULL;

    for (uint64_t done = 0; is_fine && done < count;) {
        uint32_t size;

        if (find_number(memory, first + done) != NULL) {
            done++;
            continue;
        }
        memset(data, 0, LOADED_AT_ONCE * PAGE_SIZE);
        is_fine = !tasks_current()->is_stop_wanted
            && shared_file_read(file, (first + done) * PAGE_SIZE, data, LOADED_AT_ONCE * PAGE_SIZE, &size) == FAT_OK;
        for (int i = 0; is_fine && i < LOADED_AT_ONCE && done < count; i++, done++) {
            // another program can have loaded it meanwhile
            struct SharedPage* page = find_number(memory, first + done) == NULL ? add_page(memory, first + done) : NULL;

            if (page != NULL) {
                memcpy(user_memory_reach(page->address), data + i * PAGE_SIZE, PAGE_SIZE);
            } else {
                is_fine = find_number(memory, first + done) != NULL;
            }
        }
        tasks_yield();
    }
    memory_free(data);
    return is_fine;
}

void shared_memory_add_user(uint64_t address) {
    struct SharedPage* page = find_address(address);

    page->near_users++;
    shared_memory_add_far_user(page);
}

void shared_memory_add_far_user(struct SharedPage* page) {
    page->users++;
    page->memory->users++;
}

void shared_memory_remove_user(uint64_t address) {
    struct SharedPage* page = find_address(address);

    page->near_users--;
    shared_memory_remove_far_user(page);
}

void shared_memory_remove_far_user(struct SharedPage* page) {
    page->users--;
    if (--page->memory->users == 0) {
        is_cleaning_needed = true;
    }
}

struct SharedPage* shared_memory_let_go(uint64_t address) {
    struct SharedPage* page = find_address(address);

    page->near_users--;
    return page;
}

bool shared_memory_is_loose(const struct SharedPage* page) {
    return page->address != 0 && page->near_users == 0 && page->memory->is_loaded && page != last_page;
}

uint64_t shared_memory_address(const struct SharedPage* page) {
    return page->address;
}

int shared_memory_find_loose(struct SharedPage** pages, int most) {
    int count = 0;

    for (struct SharedMemory* memory = memories; memory != NULL; memory = memory->next) {
        for (struct SharedPage* page = memory->is_loaded ? memory->pages : NULL; page != NULL && count < most; page = page->next) {
            if (shared_memory_is_loose(page)) {
                pages[count++] = page;
            }
        }
    }
    return count;
}

void shared_memory_left(struct SharedPage* page, uint32_t place) {
    remove_address(page);
    page->place = place;
}

uint64_t shared_memory_use_again(struct SharedPage* page) {
    page->near_users++;
    return page->address;
}

bool shared_memory_bring_back(bool* is_fine) {
    int count = 0;

    for (struct SharedMemory* memory = memories; memory != NULL; memory = memory->next) {
        for (struct SharedPage* page = memory->pages; page != NULL && count < BACK_AT_ONCE; page = page->next) {
            if (page->address == 0) {
                count++;
                *is_fine = user_memory_has_room_back() && shared_memory_get_back(&page, 1);
                if (!*is_fine) {
                    return true;
                }
            }
        }
    }
    return count > 0;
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
