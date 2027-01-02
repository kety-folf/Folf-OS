#include "background.h"
#include "canvas.h"
#include "desktop.h"
#include "open_files.h"
#include "pages.h"
#include "picture_memory.h"
#include "string.h"
#include "user_memory.h"

#include <stddef.h>

#define KEEP_FREE_PAGES 256 // 1 MB for everything else

static uint32_t color;
static uint32_t* picture = NULL; // as big as the screen

static uint64_t count_bytes() {
    return (uint64_t) canvas_width() * canvas_height() * sizeof(uint32_t);
}

static uint64_t count_pages() {
    return (count_bytes() + PAGE_SIZE - 1) / PAGE_SIZE;
}

void background_start() {
    color = BACKGROUND_NORMAL_COLOR;
    picture = NULL;
}

void background_end() {
    if (picture != NULL) {
        picture_memory_free(picture, count_pages());
        picture = NULL;
    }
}

void background_draw(int x, int y, int width, int height) {
    if (picture != NULL) {
        canvas_picture(0, 0, canvas_width(), canvas_height(), picture);
    } else {
        canvas_fill(x, y, width, height, color);
    }
}

int64_t background_size() {
    return desktop_is_running() ? canvas_width() | canvas_height() << 16 : PROBLEM_NO_DESKTOP;
}

int64_t background_set(uint64_t new_color, uint64_t address, uint64_t size) {
    if (!desktop_is_running()) {
        return PROBLEM_NO_DESKTOP;
    }
    if (address != 0) {
        if ((int64_t) size != background_size()) {
            return PROBLEM_BAD_CALL;
        }
        if (!user_memory_check(address, count_bytes(), false)) {
            return PROBLEM_BAD_ADDRESS;
        }
        if (picture == NULL) {
            picture = picture_memory_alloc(count_pages(), KEEP_FREE_PAGES);
            if (picture == NULL) {
                return PROBLEM_NO_MEMORY;
            }
        }
        memcpy(picture, (const void*) address, count_bytes());
    } else {
        background_end();
    }

    color = new_color & 0xFFFFFF;
    desktop_show_background();
    return 0;
}
