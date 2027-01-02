#include "linux_calls.h"
#include "clock.h"
#include "memory.h"
#include "pages.h"
#include "shared_memory.h"
#include "string.h"
#include "user_memory.h"

// The older way for Linux programs to share memory ("System V"). It is found with a number
// that they agree on, and stays until one of them removes it, even if all have ended.

#define MOST_SEGMENTS 256
#define FLAG_CREATE 01000
#define FLAG_NEW 02000
#define USE_ONLY_READ 010000
#define USE_ROUND 020000
#define USE_RUN 0100000
#define RIGHTS 0777

struct Segment {
    struct Segment* next;
    int32_t number;
    int32_t key; // 0 if nobody can find it, except with its number
    uint64_t size;
    uint32_t rights;
    uint32_t user;
    int32_t creator;
    int32_t last_program;
    int64_t times[3]; // used, left and changed
    struct SharedMemory* memory;
};

// What programs get about one
struct SegmentInfo {
    int32_t key;
    uint32_t user, group, first_user, first_group;
    uint32_t rights;
    uint64_t unused1[3];
    uint64_t size;
    int64_t times[3];
    int32_t creator;
    int32_t last_program;
    uint64_t users;
    uint64_t unused2[2];
};

static struct Segment* segments = NULL;
static int32_t next_number = 1;

static struct Segment* find(int32_t number) {
    struct Segment* segment = segments;

    while (segment != NULL && segment->number != number) {
        segment = segment->next;
    }
    return segment;
}

static bool is_owner(const struct Segment* segment) {
    return segment->user == (uint32_t) linux_get_user() || linux_get_user() == 0;
}

// rights are those of the last three bits.
static bool is_allowed(const struct Segment* segment, uint32_t rights) {
    return linux_get_user() == 0 || ((is_owner(segment) ? segment->rights >> 6 : segment->rights) & rights) == rights;
}

static int32_t own_number() {
    return tasks_number(tasks_program(tasks_current()));
}

int64_t linux_find_segment(int32_t key, uint64_t size, int flags) {
    struct Segment* segment = segments;
    int count = 0;

    for (const struct Segment* other = segments; other != NULL; other = other->next) {
        count++;
    }
    while (key != 0 && segment != NULL && segment->key != key) {
        segment = segment->next;
    }
    if (key != 0 && segment != NULL) {
        if ((flags & FLAG_CREATE) && (flags & FLAG_NEW)) {
            return LINUX_EXISTS;
        }
        if (size > segment->size) {
            return LINUX_BAD_VALUE;
        }
        uint32_t rights = (flags >> 6 | flags >> 3 | flags) & 7;
        return is_allowed(segment, rights) ? segment->number : LINUX_NO_PERMISSION;
    }

    if (key != 0 && !(flags & FLAG_CREATE)) {
        return LINUX_NOT_FOUND;
    }
    if (size == 0 || size > USER_HEAP_END - USER_HEAP_START) {
        return LINUX_BAD_VALUE;
    }
    if (size / PAGE_SIZE > pages_available()) {
        return LINUX_NO_MEMORY;
    }
    segment = count < MOST_SEGMENTS ? memory_alloc(sizeof(*segment)) : NULL;
    struct SharedMemory* memory = segment != NULL ? shared_memory_new() : NULL;
    if (memory == NULL) {
        memory_free(segment);
        return count < MOST_SEGMENTS ? LINUX_NO_MEMORY : LINUX_DISK_FULL;
    }
    *segment = (struct Segment) {
        .next = segments, .number = next_number++, .key = key, .size = size, .rights = flags & RIGHTS,
        .user = linux_get_user(), .creator = own_number(), .times = { 0, 0, clock_ms() / 1000 }, .memory = memory,
    };
    segments = segment;
    return segment->number;
}

int64_t linux_use_segment(int32_t number, uint64_t address, int flags) {
    struct Segment* segment = find(number);
    int access = flags & USE_ONLY_READ ? 1 : 3;

    if (segment == NULL || (address % PAGE_SIZE != 0 && !(flags & USE_ROUND))) {
        return LINUX_BAD_VALUE;
    }
    if (!is_allowed(segment, flags & USE_ONLY_READ ? 4 : 6)) {
        return LINUX_NO_PERMISSION;
    }
    if (address != 0 && address < PAGE_SIZE) {
        return LINUX_BAD_VALUE;
    }

    // it could be removed meanwhile
    struct SharedMemory* memory = segment->memory;
    shared_memory_keep(memory);
    int64_t result = linux_map_shared(memory, address / PAGE_SIZE * PAGE_SIZE, segment->size, access | (flags & USE_RUN ? 4 : 0), flags & USE_ONLY_READ);
    shared_memory_release(memory);
    shared_memory_clean();
    segment = find(number);
    if (result >= 0 && segment != NULL) {
        segment->last_program = own_number();
        segment->times[0] = clock_ms() / 1000;
    }
    return result == LINUX_EXISTS ? LINUX_BAD_VALUE : result;
}

int64_t linux_leave_segment(uint64_t address) {
    uint64_t number, size = 0;
    uint64_t page = address % PAGE_SIZE == 0 ? user_memory_find_shared(address) : 0;
    struct SharedMemory* memory = page != 0 ? shared_memory_find(page, &number) : NULL;

    if (memory == NULL || number != 0 || shared_memory_is_file(memory)) {
        return LINUX_BAD_VALUE;
    }
    for (struct Segment* segment = segments; segment != NULL; segment = segment->next) {
        if (segment->memory == memory) {
            segment->last_program = own_number();
            segment->times[1] = clock_ms() / 1000;
        }
    }

    // as many pages as follow each other
    while (page != 0 && shared_memory_find(page, &number) == memory && number == size / PAGE_SIZE) {
        size += PAGE_SIZE;
        page = user_memory_find_shared(address + size);
    }
    return linux_unmap(address, size);
}

static void remove_segment(struct Segment* segment) {
    struct Segment** place = &segments;

    while (*place != segment) {
        place = &(*place)->next;
    }
    *place = segment->next;
    shared_memory_release(segment->memory); // programs that use it still have it
    shared_memory_clean();
    memory_free(segment);
}

#define SEGMENT_REMOVE 0
#define SEGMENT_SET 1
#define SEGMENT_GET 2

int64_t linux_change_segment(int32_t number, int command, uint64_t address) {
    struct Segment* segment = find(number);
    struct SegmentInfo info = { 0 };

    if (segment == NULL || command < SEGMENT_REMOVE || command > SEGMENT_GET) {
        return LINUX_BAD_VALUE;
    }
    if (command != SEGMENT_GET && !is_owner(segment)) {
        return LINUX_NOT_PERMITTED;
    }
    if (command == SEGMENT_REMOVE) {
        remove_segment(segment);
        return 0;
    }
    if (!user_memory_check(address, sizeof(info), command == SEGMENT_GET)) {
        return LINUX_BAD_ADDRESS;
    }
    if (command == SEGMENT_SET) {
        memcpy(&info, (const void*) address, sizeof(info));
        segment->rights = info.rights & RIGHTS;
        segment->times[2] = clock_ms() / 1000;
        return 0;
    }
    if (!is_allowed(segment, 4)) {
        return LINUX_NO_PERMISSION;
    }

    uint64_t page = shared_memory_get_page(segment->memory, 0, false);
    info = (struct SegmentInfo) {
        .key = segment->key, .user = segment->user, .group = segment->user, .first_user = segment->user, .first_group = segment->user,
        .rights = segment->rights, .size = segment->size, .times = { segment->times[0], segment->times[1], segment->times[2] },
        .creator = segment->creator, .last_program = segment->last_program, .users = shared_memory_users(page),
    };
    memcpy((void*) address, &info, sizeof(info));
    return 0;
}
