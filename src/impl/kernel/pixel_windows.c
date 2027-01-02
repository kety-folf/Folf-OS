#include "pixel_windows.h"
#include "desktop.h"
#include "memory.h"
#include "open_files.h"
#include "string.h"
#include "tasks.h"
#include "user_memory.h"

#include <stddef.h>

// ---- What happened ----

#define MOST_EVENTS 256
#define KEPT_FREE 64 // for what is more important than where the mouse is

struct Events {
    struct Events* next;
    const struct Task* owner;
    struct PixelEvent list[MOST_EVENTS];
    int count;
};

static struct Events* all_events;

static struct Events* find_events(const struct Task* owner) {
    struct Events* events = all_events;

    while (events != NULL && events->owner != owner) {
        events = events->next;
    }
    return events;
}

static bool make_events(const struct Task* owner) {
    if (find_events(owner) != NULL) {
        return true;
    }
    struct Events* events = memory_alloc(sizeof(*events));
    if (events == NULL) {
        return false;
    }
    events->owner = owner;
    events->next = all_events;
    all_events = events;
    return true;
}

// Only the last place or size matters. But what was done with the mouse must stay in order.
static struct PixelEvent* find_older(struct Events* events, const struct PixelEvent* event) {
    if (event->kind == PIXELS_MOVED) {
        struct PixelEvent* last = events->count > 0 ? &events->list[events->count - 1] : NULL;

        return last != NULL && last->kind == PIXELS_MOVED && last->window == event->window ? last : NULL;
    }
    if (event->kind != PIXELS_RESIZED && event->kind != PIXELS_MOVED_WINDOW && event->kind != PIXELS_SCREEN_CHANGED) {
        return NULL;
    }
    for (int i = 0; i < events->count; i++) {
        if (events->list[i].kind == event->kind && events->list[i].window == event->window) {
            return &events->list[i];
        }
    }
    return NULL;
}

void pixel_events_add(const struct Task* owner, const struct PixelEvent* event) {
    struct Events* events = find_events(owner);

    if (events == NULL) {
        return;
    }
    struct PixelEvent* older = find_older(events, event);
    if (older != NULL) {
        *older = *event;
    } else if (events->count < (event->kind == PIXELS_MOVED ? MOST_EVENTS - KEPT_FREE : MOST_EVENTS)) {
        events->list[events->count++] = *event;
    }
}

void pixel_events_forget(const struct Task* owner, uint32_t window) {
    struct Events* events = find_events(owner);
    int count = 0;

    for (int i = 0; events != NULL && i < events->count; i++) {
        if (events->list[i].window != window) {
            events->list[count++] = events->list[i];
        } else if (events->list[i].kind == PIXELS_BUTTON_UP || events->list[i].kind == PIXELS_KEY_UP) {
            // the program must not think that it is held forever
            events->list[count] = events->list[i];
            events->list[count++].window = 0;
        }
    }
    if (events != NULL) {
        events->count = count;
    }
}

bool pixel_events_has(const struct Task* owner, uint32_t window, uint32_t kind) {
    const struct Events* events = find_events(owner);

    for (int i = 0; events != NULL && i < events->count; i++) {
        if (events->list[i].window == window && events->list[i].kind == kind) {
            return true;
        }
    }
    return false;
}

bool pixel_events_waiting() {
    const struct Events* events = find_events(tasks_program(tasks_current()));

    return events != NULL && events->count > 0;
}

// ---- The system calls ----

int64_t pixel_call_open(uint64_t address) {
    struct Task* owner = tasks_program(tasks_current());
    struct PixelWindow wanted;

    if (!user_memory_check(address, sizeof(wanted), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy(&wanted, (const void*) address, sizeof(wanted));
    if (!desktop_is_running()) {
        return PROBLEM_NO_DESKTOP;
    }
    if (wanted.width <= 0 || wanted.height <= 0) {
        return PROBLEM_BAD_CALL;
    }
    if (!make_events(owner)) {
        return PROBLEM_NO_MEMORY;
    }
    int number = desktop_open_pixels(owner, &wanted);
    if (number <= 0) {
        return PROBLEM_NO_MEMORY;
    }
    memcpy((void*) address, &wanted, sizeof(wanted));
    return number;
}

int64_t pixel_call_change(uint64_t number, uint64_t address, uint64_t what) {
    struct Task* owner = tasks_program(tasks_current());
    struct PixelWindow wanted;

    if (what == 0) {
        return desktop_close_pixels(owner, number) ? 0 : PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(address, sizeof(wanted), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy(&wanted, (const void*) address, sizeof(wanted));
    if (((what & PIXELS_SIZE) && (wanted.width <= 0 || wanted.height <= 0)) || !desktop_change_pixels(owner, number, &wanted, what)) {
        return PROBLEM_BAD_CALL;
    }
    memcpy((void*) address, &wanted, sizeof(wanted));
    return 0;
}

int64_t pixel_call_show(uint64_t number, uint64_t address) {
    struct PixelPart part;

    if (!user_memory_check(address, sizeof(part), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy(&part, (const void*) address, sizeof(part));
    if (part.width <= 0 || part.height <= 0 || part.width > PIXELS_MOST || part.height > PIXELS_MOST || part.stride < (uint64_t) part.width
        || part.stride > UINT32_MAX) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check((uint64_t) part.pixels, ((uint64_t) (part.height - 1) * part.stride + part.width) * sizeof(uint32_t), false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    return desktop_show_pixels(tasks_program(tasks_current()), number, &part) ? 0 : PROBLEM_BAD_CALL;
}

int64_t pixel_call_next_event(uint64_t address) {
    struct Events* events = find_events(tasks_program(tasks_current()));

    if (!user_memory_check(address, sizeof(struct PixelEvent), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    if (events == NULL || events->count == 0) {
        struct PixelEvent nothing = { 0 };

        if (events != NULL) {
            desktop_read_pointer(&nothing); // for programs that want to know where it is outside their windows
        }
        memcpy((void*) address, &nothing, sizeof(nothing));
        return 0;
    }
    memcpy((void*) address, &events->list[0], sizeof(struct PixelEvent));
    events->count--;
    for (int i = 0; i < events->count; i++) {
        events->list[i] = events->list[i + 1];
    }
    return 1;
}

void pixel_windows_end() {
    struct Task* owner = tasks_current();

    for (struct Events** place = &all_events; *place != NULL; place = &(*place)->next) {
        if ((*place)->owner == owner) {
            struct Events* events = *place;

            desktop_close_all_pixels(owner);
            *place = events->next;
            memory_free(events);
            return;
        }
    }
}
