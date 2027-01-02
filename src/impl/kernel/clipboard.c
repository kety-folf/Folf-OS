#include "clipboard.h"
#include "memory.h"
#include "open_files.h"
#include "string.h"
#include "user_memory.h"

struct Content {
    int kind;
    uint8_t* data; // NULL if there is nothing
    size_t size;
};

static struct Content copied;
static struct Content dragged;

static struct Content* find_content(int kind) {
    return kind == CLIPBOARD_DRAGGED ? &dragged : &copied;
}

bool clipboard_keep(int kind, const void* data, size_t size) {
    struct Content* content = find_content(kind);
    uint8_t* memory = size > 0 ? memory_alloc(size) : NULL;

    if (size > 0 && memory == NULL) {
        return false;
    }
    if (size > 0) {
        memcpy(memory, data, size);
    }
    memory_free(content->data);
    *content = (struct Content) { .kind = kind, .data = memory, .size = size };
    return true;
}

const uint8_t* clipboard_find(int kind, size_t* size) {
    const struct Content* content = find_content(kind);

    *size = content->kind == kind ? content->size : 0;
    return *size > 0 ? content->data : NULL;
}

void clipboard_forget() {
    clipboard_keep(CLIPBOARD_TEXT, NULL, 0);
    clipboard_keep(CLIPBOARD_DRAGGED, NULL, 0);
}

int64_t clipboard_call_put(uint64_t kind, uint64_t address, uint64_t size) {
    if (kind < CLIPBOARD_TEXT || kind > CLIPBOARD_DRAGGED || size > CLIPBOARD_SIZE) {
        return PROBLEM_BAD_CALL;
    }
    if (size > 0 && !user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    return clipboard_keep(kind, (const void*) address, size) ? 0 : PROBLEM_NO_MEMORY;
}

int64_t clipboard_call_get(uint64_t kind, uint64_t address, uint64_t room) {
    size_t size;

    if (kind < CLIPBOARD_TEXT || kind > CLIPBOARD_DRAGGED) {
        return PROBLEM_BAD_CALL;
    }
    const uint8_t* data = clipboard_find(kind, &size);
    size_t part = size < room ? size : room;
    if (part > 0) {
        if (!user_memory_check(address, part, true)) {
            return PROBLEM_BAD_ADDRESS;
        }
        memcpy((void*) address, data, part);
    }
    return size;
}
