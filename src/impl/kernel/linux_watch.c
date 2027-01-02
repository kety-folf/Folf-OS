#include "linux_calls.h"
#include "memory.h"
#include "net.h"
#include "streams.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

// Lists of files to wait for, which Linux calls "epoll". A program makes one once, and
// then only asks what is new. Such a list is itself an open file.

#define MAX_ITEMS 1024 // in one list

#define FLAG_BOTH 2 // open for reading and writing
#define FLAG_CLOSE_ON_START 02000000

#define COMMAND_ADD 1
#define COMMAND_REMOVE 2
#define COMMAND_CHANGE 3

// What to wait for. The lower bits are the same as in linux_wait.c.
#define READY_READ 0x041
#define ALWAYS_WANTED 0x018 // problems, and that the other side is gone
#define ONLY_ONE 0x10000000 // wake only one of several lists. We may wake them all.
#define STAY_AWAKE 0x20000000 // for laptops
#define ONCE 0x40000000 // then the program has to ask for it again
#define ONLY_NEWS 0x80000000 // don't tell about the same thing twice
#define SETTINGS (ONLY_ONE | STAY_AWAKE | ONCE | ONLY_NEWS)
#define ALLOWED_WITH_ONLY_ONE (0x01D | ONLY_ONE | STAY_AWAKE | ONLY_NEWS)

// A file is known by its number too: the program can add a copy of the number.
struct WatchItem {
    struct WatchItem* next;
    struct LinuxFile* file; // doesn't count as a user of it
    int number;
    uint32_t wanted;
    uint64_t data; // what the program wants to get back
    bool was_told;
    uint64_t news; // when it was told
};

struct LinuxWatch {
    struct LinuxWatch* next; // in the list of all of them
    struct WatchItem* items;
    int count;
};

// As programs give and get it
struct Event {
    uint32_t ready;
    uint64_t data;
} __attribute__((packed));

static struct LinuxWatch* first_watch = NULL;

// ---- Making and ending ----

int64_t linux_make_watch(int flags) {
    if (flags & ~FLAG_CLOSE_ON_START) {
        return LINUX_BAD_VALUE;
    }

    struct LinuxWatch* watch = memory_alloc(sizeof(*watch));
    if (watch == NULL) {
        return LINUX_NO_MEMORY;
    }
    int64_t number = linux_add_file(LINUX_WATCH, watch, flags | FLAG_BOTH);
    if (number < 0) {
        memory_free(watch);
        return number;
    }
    watch->next = first_watch;
    first_watch = watch;
    return number;
}

static void remove_item(struct LinuxWatch* watch, struct WatchItem** place) {
    struct WatchItem* item = *place;

    *place = item->next;
    watch->count--;
    memory_free(item);
}

void linux_close_watch(struct LinuxWatch* watch) {
    while (watch->items != NULL) {
        remove_item(watch, &watch->items);
    }
    for (struct LinuxWatch** place = &first_watch; *place != NULL; place = &(*place)->next) {
        if (*place == watch) {
            *place = watch->next;
            break;
        }
    }
    memory_free(watch);
}

void linux_forget_watched(const struct LinuxFile* file) {
    for (struct LinuxWatch* watch = first_watch; watch != NULL; watch = watch->next) {
        for (struct WatchItem** place = &watch->items; *place != NULL;) {
            if ((*place)->file == file) {
                remove_item(watch, place);
            } else {
                place = &(*place)->next;
            }
        }
    }
}

// ---- Changing ----

static struct WatchItem** find_item(struct LinuxWatch* watch, const struct LinuxFile* file, int number) {
    struct WatchItem** place = &watch->items;

    while (*place != NULL && ((*place)->file != file || (*place)->number != number)) {
        place = &(*place)->next;
    }
    return place;
}

// A list can be in another one, but not deeper. So they can't go around in a circle.
static bool is_too_deep(const struct LinuxFile* list, const struct LinuxFile* added) {
    for (const struct WatchItem* item = added->watch->items; item != NULL; item = item->next) {
        if (item->file->kind == LINUX_WATCH) {
            return true;
        }
    }
    for (const struct LinuxWatch* watch = first_watch; watch != NULL; watch = watch->next) {
        for (const struct WatchItem* item = watch->items; item != NULL; item = item->next) {
            if (item->file == list) {
                return true;
            }
        }
    }
    return false;
}

static int64_t add_item(struct LinuxWatch* watch, struct LinuxFile* file, int number, const struct Event* event) {
    struct WatchItem* item = watch->count < MAX_ITEMS ? memory_alloc(sizeof(*item)) : NULL;

    if (item == NULL) {
        return watch->count < MAX_ITEMS ? LINUX_NO_MEMORY : LINUX_DISK_FULL;
    }
    *item = (struct WatchItem) { .file = file, .number = number, .wanted = event->ready, .data = event->data };
    *find_item(watch, NULL, 0) = item; // at the end
    watch->count++;
    return 0;
}

int64_t linux_change_watch(uint64_t list_number, int command, uint64_t number, uint64_t address) {
    struct LinuxFile* list = linux_get_file(list_number);
    struct LinuxFile* file = linux_get_file(number);
    struct Event event = { 0 };

    if (command != COMMAND_REMOVE) {
        if (!user_memory_check(address, sizeof(event), false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(&event, (const void*) address, sizeof(event));
    }
    if (list == NULL || file == NULL) {
        return LINUX_BAD_FILE;
    }
    if (!linux_can_wait(file)) {
        return LINUX_NOT_PERMITTED; // files on the disk are always ready
    }
    if (list == file || list->kind != LINUX_WATCH) {
        return LINUX_BAD_VALUE;
    }
    if (event.ready & ONLY_ONE) {
        if (command != COMMAND_ADD || file->kind == LINUX_WATCH || (event.ready & ~ALLOWED_WITH_ONLY_ONE)) {
            return LINUX_BAD_VALUE;
        }
    }
    if (command == COMMAND_ADD && file->kind == LINUX_WATCH && is_too_deep(list, file)) {
        return LINUX_LOOP;
    }

    struct WatchItem** place = find_item(list->watch, file, number);
    switch (command) {
        case COMMAND_ADD: return *place != NULL ? LINUX_EXISTS : add_item(list->watch, file, number, &event);
        case COMMAND_REMOVE:
            if (*place == NULL) {
                return LINUX_NOT_FOUND;
            }
            remove_item(list->watch, place);
            return 0;
        case COMMAND_CHANGE:
            if (*place == NULL) {
                return LINUX_NOT_FOUND;
            }
            if ((*place)->wanted & ONLY_ONE) {
                return LINUX_BAD_VALUE;
            }
            (*place)->wanted = event.ready;
            (*place)->data = event.data;
            (*place)->was_told = false; // what is ready now is new again
            return 0;
        default: return LINUX_BAD_VALUE;
    }
}

// ---- Waiting ----

// Something else for each thing that happens to a file. So nothing is missed between two
// questions, even if it looks the same both times.
static uint64_t get_news(const struct LinuxFile* file, uint32_t wanted) {
    if (linux_is_event(file)) {
        return linux_event_news(file, wanted);
    }
    return file->stream != NULL ? stream_news(file->stream) : linux_terminal_news(file);
}

// What to tell the program about one file now. 0 is nothing.
static uint32_t check_item(const struct WatchItem* item) {
    uint32_t wanted = item->wanted & ~SETTINGS;

    if (wanted == 0 && (item->wanted & ONCE) && item->was_told) {
        return 0; // it has to ask again
    }
    if ((item->wanted & ONLY_NEWS) && item->was_told && item->file->kind != LINUX_WATCH && get_news(item->file, wanted) == item->news) {
        return 0;
    }
    return (uint16_t) linux_get_ready(item->file, wanted | ALWAYS_WANTED);
}

bool linux_watch_is_ready(const struct LinuxWatch* watch) {
    for (const struct WatchItem* item = watch->items; item != NULL; item = item->next) {
        if (check_item(item) != 0) {
            return true;
        }
    }
    return false;
}

// Tell what is ready, up to count. What was told goes to the end, so that with a short
// list of answers, every file gets its turn.
static int64_t tell(struct LinuxWatch* watch, uint64_t address, int count) {
    struct WatchItem** place = &watch->items;
    struct WatchItem* told = NULL;
    struct WatchItem** told_end = &told;
    int64_t done = 0;

    while (*place != NULL && done < count) {
        struct WatchItem* item = *place;
        struct Event event = { .ready = check_item(item), .data = item->data };

        if (event.ready == 0) {
            place = &item->next;
            continue;
        }
        if (!user_memory_check(address, sizeof(event), true)) {
            done = done > 0 ? done : LINUX_BAD_ADDRESS;
            break;
        }
        memcpy((void*) address, &event, sizeof(event));
        address += sizeof(event);
        done++;

        item->was_told = true;
        if (item->file->kind != LINUX_WATCH) {
            item->news = get_news(item->file, item->wanted);
        }
        if (item->wanted & ONCE) {
            item->wanted &= SETTINGS;
        }
        *place = item->next;
        item->next = NULL;
        *told_end = item;
        told_end = &item->next;
    }

    while (*place != NULL) {
        place = &(*place)->next;
    }
    *place = told;
    return done;
}

int64_t linux_wait_watch(uint64_t number, uint64_t address, int count, int64_t wait) {
    struct LinuxFile* list = linux_get_file(number);
    uint64_t start = timer_ms();

    if (count <= 0 || count > INT32_MAX / (int) sizeof(struct Event)) {
        return LINUX_BAD_VALUE;
    }
    if (list == NULL) {
        return LINUX_BAD_FILE;
    }
    if (list->kind != LINUX_WATCH) {
        return LINUX_BAD_VALUE;
    }

    while (true) {
        net_poll();

        int64_t result = tell(list->watch, address, count);
        if (result != 0 || (wait >= 0 && timer_ms() - start >= (uint64_t) wait)) {
            return result;
        }
        if (tasks_is_interrupted()) {
            return LINUX_INTERRUPTED;
        }
        timer_rest();
    }
}
