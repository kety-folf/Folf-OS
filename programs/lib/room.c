#include "room.h"

#define STEP (1024 * 1024)
#define READ_SIZE (64 * 1024)

static uint8_t* start = NULL;
static size_t size = 0;
static size_t used = 0;

// New memory always comes right after the old.
static bool make_room(size_t more) {
    if (more <= size - used) {
        return true;
    }
    size_t missing = more - (size - used);
    size_t step = missing > STEP ? missing : STEP;
    uint8_t* memory = memory_grow(step);

    if (memory == NULL && step > missing) {
        step = missing;
        memory = memory_grow(step);
    }
    if (memory == NULL) {
        return false;
    }
    if (start == NULL) {
        start = memory;
    }
    size = (size_t) (memory - start) + step;
    return true;
}

void* room_take(size_t wanted) {
    if (wanted > SIZE_MAX / 2) {
        return NULL;
    }
    wanted = (wanted + 15) / 16 * 16;
    if (!make_room(wanted)) {
        return NULL;
    }
    void* memory = start + used;
    used += wanted;
    return memory;
}

size_t room_used() {
    return used;
}

void room_reset(size_t to) {
    used = to;
}

const char* room_read_file(const char* path, uint8_t** data, size_t* file_size) {
    int file = file_open(path);
    size_t done = 0;

    if (file < 0) {
        return "can't open it";
    }
    uint8_t* memory = NULL;
    while (true) {
        int64_t length;

        if (room_take(READ_SIZE) == NULL) {
            file_close(file);
            return "not enough memory";
        }
        if (done == 0) {
            memory = start + used - READ_SIZE;
        }
        // these pieces are all after each other
        length = file_read(file, memory + done, READ_SIZE);
        if (length < 0) {
            file_close(file);
            return "can't read it";
        }
        done += length;
        if (length < READ_SIZE) {
            break;
        }
    }
    file_close(file);
    *data = memory;
    *file_size = done;
    return NULL;
}
