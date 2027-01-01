#include "linux_calls.h"
#include "pages.h"
#include "program.h"
#include "user_memory.h"

#define CAN_READ 1
#define CAN_WRITE 2
#define CAN_RUN 4

#define MAP_SHARED 1
#define MAP_FIXED 0x10 // exactly at this address, whatever is there now
#define MAP_EMPTY 0x20 // not from a file
#define MAP_FIXED_KEEP 0x100000 // the same, but only if nothing is there

// Where memory is given out, if the program doesn't say where
#define PLACE_START USER_HEAP_END
#define PLACE_END (USER_STACK_END - 16 * 1024 * 1024) // leave room for the stack

#define PAGES_PER_TURN 256

static uint64_t round_up(uint64_t size) {
    return (size + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
}

// Is this a whole part of the memory that programs can have?
static bool is_good_place(uint64_t address, uint64_t size) {
    return address % PAGE_SIZE == 0 && address >= USER_START && address < USER_STACK_END && size <= USER_STACK_END - address;
}

static bool set_pages(uint64_t start, uint64_t end, int access) {
    uint64_t done = 0;

    for (uint64_t address = start; address < end; address += PAGE_SIZE) {
        // other programs may take memory while this one waits
        if (++done % PAGES_PER_TURN == 0) {
            tasks_yield();
        }
        if (tasks_current()->is_stop_wanted || pages_available() < PROGRAM_KEEP_FREE_PAGES
            || !user_memory_set_page(address, access & CAN_READ, access & CAN_WRITE, access & CAN_RUN)) {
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

    return num_pages + num_pages / 512 + PROGRAM_KEEP_FREE_PAGES <= pages_available();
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

static int64_t map(uint64_t address, uint64_t size, int access, int flags, uint64_t number, uint64_t position) {
    bool is_fixed = flags & (MAP_FIXED | MAP_FIXED_KEEP);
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
        // The program gets a copy, so its changes could never reach the file.
        if (file->kind != LINUX_FILE || ((flags & MAP_SHARED) && (access & CAN_WRITE))) {
            return LINUX_NO_DEVICE;
        }
    }

    size = round_up(size);
    if (is_fixed) {
        if (!is_good_place(address, size)) {
            return LINUX_BAD_VALUE;
        }
        if ((flags & MAP_FIXED_KEEP) && user_memory_find_free(address, address + size, size) == 0) {
            return LINUX_EXISTS;
        }
        user_memory_remove(address, address + size);
    } else {
        address = user_memory_find_free(PLACE_START, PLACE_END, size);
        if (address == 0) {
            return LINUX_NO_MEMORY;
        }
    }

    if (access != 0 && !is_enough_free(size)) {
        return LINUX_NO_MEMORY;
    }
    if (!set_pages(address, address + size, file != NULL ? CAN_READ | CAN_WRITE : access)) {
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
    }
    return set_pages(address, end, access) ? 0 : LINUX_NO_MEMORY;
}

int64_t linux_protect(uint64_t address, uint64_t size, int access) {
    return start_changing() ? stop_changing(protect(address, size, access)) : LINUX_INTERRUPTED;
}
