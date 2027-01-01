#include "screen_size.h"
#include "desktop.h"
#include "graphics.h"
#include "open_files.h"
#include "permissions.h"
#include "string.h"
#include "user_memory.h"

#include <stdbool.h>
#include <stddef.h>

static uint32_t portable_size = 0; // until the computer is switched off
static struct FatVolume* installed_volume = NULL; // known before anyone logs in

void screen_size_start(struct FatVolume* volume) {
    installed_volume = volume;
}

uint32_t screen_size_wanted() {
    return installed_volume == NULL ? portable_size : screen_size_read(installed_volume);
}

static enum FatResult save(uint32_t size) {
    if (installed_volume == NULL) {
        portable_size = size;
        return FAT_OK;
    }
    return screen_size_write(installed_volume, size);
}

// ---- System calls ----

int64_t screen_size_call_list(uint64_t address, uint64_t room) {
    uint32_t sizes[GRAPHICS_MOST_SIZES];
    int count = desktop_is_running() ? graphics_get_sizes(sizes) : 0;

    if (!desktop_is_running()) {
        return PROBLEM_NO_DESKTOP;
    }
    if (room < (uint64_t) count) {
        count = room;
    }
    if (!user_memory_check(address, count * sizeof(sizes[0]), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy((void*) address, sizes, count * sizeof(sizes[0]));
    return count;
}

static bool is_possible(uint32_t size) {
    uint32_t sizes[GRAPHICS_MOST_SIZES];
    int count = graphics_get_sizes(sizes);

    for (int i = 0; i < count; i++) {
        if (sizes[i] == size) {
            return true;
        }
    }
    return false;
}

int64_t screen_size_call_choose(uint64_t size, uint64_t how) {
    if (!desktop_is_running()) {
        return PROBLEM_NO_DESKTOP;
    }
    if (how == SCREEN_BACK) {
        desktop_end_trial(false);
        return 0;
    }
    if (size > UINT32_MAX || !is_possible(size) || how > SCREEN_KEEP) {
        return PROBLEM_BAD_CALL;
    }
    // it is for everyone, and while starting nobody is logged in to change it back
    if (!permissions_is_admin()) {
        return -(int64_t) FAT_NOT_ALLOWED;
    }

    bool needs_restart = graphics_needs_restart();
    if (needs_restart && permissions_is_portable()) {
        return PROBLEM_BAD_CALL; // it would be forgotten
    }
    if (how == SCREEN_TRY) {
        if (!needs_restart) {
            desktop_try_size(size);
        }
        return needs_restart;
    }
    if (!needs_restart && !desktop_end_trial(true)) {
        return PROBLEM_BAD_CALL; // too late, it is the old one again
    }

    enum FatResult result = save(size);
    return result == FAT_OK ? needs_restart : -(int64_t) result;
}
