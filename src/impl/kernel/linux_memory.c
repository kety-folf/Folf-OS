#include "linux_calls.h"
#include "pages.h"
#include "program.h"
#include "shared_memory.h"
#include "user_memory.h"

#define CAN_READ 1
#define CAN_WRITE 2
#define CAN_RUN 4

#define MAP_KIND 0xF
#define MAP_SHARED 1
#define MAP_SHARED_CHECKED 3 // the same, with a promise to know all flags
#define MAP_FIXED 0x10 // exactly at this address, whatever is there now
#define MAP_EMPTY 0x20 // not from a file
#define MAP_FIXED_KEEP 0x100000 // the same, but only if nothing is there

// Where memory is given out, if the program doesn't say where
#define PLACE_START USER_HEAP_END
#define PLACE_END (USER_STACK_END - 16 * 1024 * 1024) // leave room for the stack

#define MAP_NO_LIMIT 0x4000 // it knows that this can be more than there is

#define PAGES_PER_TURN 256
#define SMALL (64 * 1024) // memory up to this is given at once
#define TABLES_PER_TURN 64 // each is for 2 MB

// Advice about memory
#define ADVICE_EMPTY 4
#define ADVICE_REMOVE 9

static uint64_t round_up(uint64_t size) {
    return (size + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
}

// Is this a whole part of the memory that programs can have?
static bool is_good_place(uint64_t address, uint64_t size) {
    return address % PAGE_SIZE == 0 && user_memory_is_place(address, size);
}

static bool set_pages(uint64_t start, uint64_t end, int access) {
    uint64_t done = 0;

    for (uint64_t address = start; address < end; address += PAGE_SIZE) {
        // other programs may take memory while this one waits
        if (++done % PAGES_PER_TURN == 0) {
            tasks_yield();
        }
        if (tasks_current()->is_stop_wanted || user_memory_room() < PROGRAM_KEEP_FREE_PAGES
            || !user_memory_set_page(address, access & CAN_READ, access & CAN_WRITE, access & CAN_RUN)) {
            return false;
        }
    }

    user_memory_changed();
    return true;
}

// Like set_pages, but memory is only used when the program touches it.
static bool promise_pages(uint64_t start, uint64_t end, int access) {
    uint64_t done = 0;

    while (start < end) {
        if (++done % TABLES_PER_TURN == 0) {
            tasks_yield();
        }
        start = tasks_current()->is_stop_wanted ? 0 : user_memory_promise(start, end, access & CAN_READ, access & CAN_WRITE, access & CAN_RUN);
        if (start == 0) {
            return false;
        }
    }
    user_memory_changed();
    return true;
}

// Changing memory can take a while, and then other threads run too. Only one of them can do
// it at a time, or two could get the same place. False if the program ends.
static bool start_changing() {
    struct LinuxProgram* program = tasks_current()->linux_program;

    while (program->is_memory_changing) {
        if (tasks_current()->is_stop_wanted) {
            return false;
        }
        tasks_yield();
    }
    program->is_memory_changing = true;
    return true;
}

static int64_t stop_changing(int64_t result) {
    tasks_current()->linux_program->is_memory_changing = false;
    return result;
}

static bool is_enough_free(uint64_t size) {
    uint64_t num_pages = size / PAGE_SIZE;

    return num_pages + num_pages / 512 + PROGRAM_KEEP_FREE_PAGES <= user_memory_room();
}

// The result is always where the memory ends now, even if it couldn't be changed.
static int64_t set_memory_end(uint64_t address) {
    struct LinuxProgram* program = tasks_current()->linux_program;
    uint64_t old = round_up(program->memory_end);
    uint64_t new = round_up(address);

    if (address < USER_HEAP_START || address > USER_HEAP_END) {
        return program->memory_end;
    }
    if (new > old) {
        if (!is_enough_free(new - old)) {
            return program->memory_end;
        }
        if (!set_pages(old, new, CAN_READ | CAN_WRITE)) {
            user_memory_remove(old, new);
            return program->memory_end;
        }
    } else {
        user_memory_remove(new, old);
    }

    program->memory_end = address;
    return address;
}

int64_t linux_set_memory_end(uint64_t address) {
    return start_changing() ? stop_changing(set_memory_end(address)) : LINUX_INTERRUPTED;
}

// Find a place, or free the one that the program wants.
static int64_t take_place(uint64_t address, uint64_t size, int flags) {
    if (!(flags & (MAP_FIXED | MAP_FIXED_KEEP))) {
        address = user_memory_find_free(PLACE_START, PLACE_END, size);
        return address != 0 ? (int64_t) address : LINUX_NO_MEMORY;
    }
    if (!is_good_place(address, size)) {
        return LINUX_BAD_VALUE;
    }
    if ((flags & MAP_FIXED_KEEP) && user_memory_find_free(address, address + size, size) == 0) {
        return LINUX_EXISTS;
    }
    user_memory_remove(address, address + size);
    return address;
}

// Memory that other programs can have too. It starts with this page of it.
static int64_t map_shared(struct SharedMemory* memory, int64_t address, uint64_t size, uint64_t first, int access, bool is_protected) {
    if (!is_enough_free(size)) {
        return LINUX_NO_MEMORY;
    }
    for (uint64_t done = 0; done < size; done += PAGE_SIZE) {
        if (done / PAGE_SIZE % PAGES_PER_TURN == PAGES_PER_TURN - 1) {
            tasks_yield();
        }
        uint64_t page = tasks_current()->is_stop_wanted ? 0 : shared_memory_get_page(memory, first + done / PAGE_SIZE, access & CAN_WRITE);

        if (page == 0 || !user_memory_set_shared(address + done, page, access & CAN_READ, access & CAN_WRITE, access & CAN_RUN, is_protected)) {
            user_memory_remove(address, address + size);
            return LINUX_NO_MEMORY;
        }
    }
    user_memory_changed();
    return address;
}

int64_t linux_map_shared(struct SharedMemory* memory, uint64_t address, uint64_t size, int access, bool is_protected) {
    if (!start_changing()) {
        return LINUX_INTERRUPTED;
    }
    int64_t place = take_place(address, round_up(size), address != 0 ? MAP_FIXED_KEEP : 0);

    return stop_changing(place < 0 ? place : map_shared(memory, place, round_up(size), 0, access, is_protected));
}

static int64_t map_shared_file(struct LinuxFile* file, int64_t address, uint64_t size, uint64_t first, int access) {
    struct SharedMemory* memory = file != NULL ? shared_memory_of_file(file->file) : shared_memory_new();

    if (memory == NULL) {
        return LINUX_NO_MEMORY;
    }
    int64_t result = map_shared(memory, address, size, first, access, file != NULL && !linux_can_write(file));
    shared_memory_release(memory); // the program has it now
    shared_memory_clean();
    return result;
}

// A file that only this program can change in its memory. Most of them are libraries that others
// have as well.
static int64_t map_loaded(struct SharedMemory* memory, struct LinuxFile* file, uint64_t address, uint64_t size, uint64_t first, int access) {
    bool is_fine = shared_memory_load(memory, file->file, first, size / PAGE_SIZE);

    for (uint64_t done = 0; is_fine && done < size; done += PAGE_SIZE) {
        struct SharedPage* away = shared_memory_find_away(memory, first + done / PAGE_SIZE);
        uint64_t page = away == NULL ? shared_memory_get_page(memory, first + done / PAGE_SIZE, false) : 0;

        is_fine = away != NULL ? user_memory_set_loaded_away(address + done, away, access & CAN_READ, access & CAN_WRITE, access & CAN_RUN)
            : page != 0 && user_memory_set_loaded(address + done, page, access & CAN_READ, access & CAN_WRITE, access & CAN_RUN);
    }
    user_memory_changed();
    if (!is_fine) {
        user_memory_remove(address, address + size);
    }
    shared_memory_release(memory);
    shared_memory_clean();
    return is_fine ? (int64_t) address : LINUX_NO_MEMORY;
}

static int64_t map(uint64_t address, uint64_t size, int access, int flags, uint64_t number, uint64_t position) {
    int kind = flags & MAP_KIND;
    bool is_shared = kind == MAP_SHARED || kind == MAP_SHARED_CHECKED;
    struct LinuxFile* file = flags & MAP_EMPTY ? NULL : linux_get_file(number);

    if (size == 0 || position % PAGE_SIZE != 0) {
        return LINUX_BAD_VALUE;
    }
    if (size > PLACE_END - USER_START) {
        return LINUX_NO_MEMORY;
    }
    if (!(flags & MAP_EMPTY)) {
        if (file == NULL) {
            return LINUX_BAD_FILE;
        }
        if (file->kind != LINUX_FILE && file->kind != LINUX_ZERO) {
            return LINUX_NO_DEVICE;
        }
        if (!linux_can_read(file) || (is_shared && file->kind == LINUX_FILE && (access & CAN_WRITE) && !linux_can_write(file))) {
            return LINUX_NO_PERMISSION;
        }
        file = file->kind == LINUX_ZERO ? NULL : file;
    }

    size = round_up(size);
    int64_t place = take_place(address, size, flags);
    if (place < 0) {
        return place;
    }
    address = place;
    if (is_shared) {
        return map_shared_file(file, address, size, position / PAGE_SIZE, access);
    }

    struct SharedMemory* loaded = file != NULL ? shared_memory_of_loaded(file->file) : NULL;
    if (loaded != NULL) {
        return map_loaded(loaded, file, address, size, position / PAGE_SIZE, access);
    }
    if (access != 0 && (file != NULL || !(flags & MAP_NO_LIMIT)) && !is_enough_free(size)) {
        return LINUX_NO_MEMORY;
    }
    if (file == NULL && (size > SMALL || access == 0) ? !promise_pages(address, address + size, access)
        : !set_pages(address, address + size, file != NULL ? CAN_READ | CAN_WRITE : access)) {
        user_memory_remove(address, address + size);
        return LINUX_NO_MEMORY;
    }
    if (file != NULL) {
        int64_t result = linux_read_at(number, address, size, position);

        if (result >= 0 && !set_pages(address, address + size, access)) {
            result = LINUX_NO_MEMORY;
        }
        if (result < 0) {
            user_memory_remove(address, address + size);
            return result;
        }
    }

    return address;
}

int64_t linux_map(uint64_t address, uint64_t size, int access, int flags, uint64_t number, uint64_t position) {
    return start_changing() ? stop_changing(map(address, size, access, flags, number, position)) : LINUX_INTERRUPTED;
}

int64_t linux_unmap(uint64_t address, uint64_t size) {
    if (size == 0 || size > USER_STACK_END - USER_START || !is_good_place(address, round_up(size))) {
        return LINUX_BAD_VALUE;
    }
    if (!start_changing()) {
        return LINUX_INTERRUPTED;
    }
    user_memory_remove(address, address + round_up(size));
    return stop_changing(0);
}

// Save what was written to files that are in memory.
int64_t linux_save_memory(uint64_t address, uint64_t size, int flags) {
    struct SharedMemory* last = NULL;
    int64_t result = 0;

    if (address % PAGE_SIZE != 0 || (flags & ~7) || (flags & 5) == 5) {
        return LINUX_BAD_VALUE;
    }
    if (size > USER_STACK_END - USER_START || (size != 0 && !is_good_place(address, round_up(size)))) {
        return LINUX_NO_MEMORY;
    }
    for (uint64_t page = address; page < address + round_up(size); page += PAGE_SIZE) {
        uint64_t number, shared = user_memory_find_shared(page);
        struct SharedMemory* memory = shared != 0 ? shared_memory_find(shared, &number) : NULL;

        if (!user_memory_is_taken(page)) {
            return LINUX_NO_MEMORY;
        }
        if (memory != NULL && memory != last) {
            int64_t problem = linux_problem(shared_memory_save_all(memory));

            result = problem != 0 ? problem : result;
            last = memory;
        }
    }
    return result;
}

// Everything is always in memory, so this only tells if anything is there at all.
int64_t linux_check_memory(uint64_t address, uint64_t size, uint64_t answer) {
    if (address % PAGE_SIZE != 0) {
        return LINUX_BAD_VALUE;
    }
    if (size > USER_STACK_END - USER_START || !is_good_place(address, round_up(size))) {
        return LINUX_NO_MEMORY;
    }

    uint64_t num_pages = round_up(size) / PAGE_SIZE;
    if (!user_memory_check(answer, num_pages, true)) {
        return LINUX_BAD_ADDRESS;
    }
    for (uint64_t i = 0; i < num_pages; i++) {
        if (!user_memory_is_taken(address + i * PAGE_SIZE)) {
            return LINUX_NO_MEMORY;
        }
        ((uint8_t*) answer)[i] = 1;
    }
    return 0;
}

static int64_t protect(uint64_t address, uint64_t size, int access) {
    if (address % PAGE_SIZE != 0) {
        return LINUX_BAD_VALUE;
    }
    if (size > USER_STACK_END - USER_START || !is_good_place(address, round_up(size))) {
        return LINUX_NO_MEMORY;
    }

    uint64_t end = address + round_up(size);
    for (uint64_t page = address; page < end; page += PAGE_SIZE) {
        if (!user_memory_is_taken(page)) {
            return LINUX_NO_MEMORY;
        }
        if ((access & CAN_WRITE) && user_memory_is_protected(page)) {
            return LINUX_NO_PERMISSION;
        }
    }
    return promise_pages(address, end, access) ? 0 : LINUX_NO_MEMORY;
}

int64_t linux_advise_memory(uint64_t address, uint64_t size, int advice) {
    uint64_t end = address + round_up(size);

    if (address % PAGE_SIZE != 0 || size > USER_STACK_END - USER_START) {
        return LINUX_BAD_VALUE;
    }
    if (size == 0) {
        return 0;
    }
    if (!is_good_place(address, round_up(size))) {
        return LINUX_NO_MEMORY;
    }
    if (advice == ADVICE_REMOVE) {
        return LINUX_BAD_VALUE; // only for some files
    }
    if (advice != ADVICE_EMPTY) {
        return 0; // the rest doesn't have to do anything
    }
    if (!start_changing()) {
        return LINUX_INTERRUPTED;
    }
    for (uint64_t done = 1; address < end && !tasks_current()->is_stop_wanted; done++) {
        address = user_memory_empty(address, end);
        if (done % TABLES_PER_TURN == 0) {
            tasks_yield();
        }
    }
    return stop_changing(0);
}

int64_t linux_protect(uint64_t address, uint64_t size, int access) {
    return start_changing() ? stop_changing(protect(address, size, access)) : LINUX_INTERRUPTED;
}
