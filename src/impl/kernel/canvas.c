#include "canvas.h"
#include "pages.h"

#include <stddef.h>

#define MAX_ROW 1920 // the same as in graphics.c

// The mouse pointer: X is black, O is white
#define POINTER_WIDTH 12
#define POINTER_HEIGHT 19
static const char pointer[POINTER_HEIGHT][POINTER_WIDTH + 1] = {
    "X           ",
    "XX          ",
    "XOX         ",
    "XOOX        ",
    "XOOOX       ",
    "XOOOOX      ",
    "XOOOOOX     ",
    "XOOOOOOX    ",
    "XOOOOOOOX   ",
    "XOOOOOOOOX  ",
    "XOOOOOOOOOX ",
    "XOOOOOOXXXXX",
    "XOOOXOOX    ",
    "XOOXXOOX    ",
    "XOX  XOOX   ",
    "XX   XOOX   ",
    "X     XOOX  ",
    "      XOOX  ",
    "       XX   ",
};

static struct Graphics screen;
static uint32_t* picture = NULL;
static bool has_pointer;
static int pointer_x;
static int pointer_y;

static uint64_t count_pages() {
    return ((uint64_t) screen.width * screen.height * sizeof(uint32_t) + PAGE_SIZE - 1) / PAGE_SIZE;
}

bool canvas_start(const struct Graphics* graphics) {
    if (graphics->width > MAX_ROW) {
        return false;
    }
    screen = *graphics;
    has_pointer = false;
    picture = pages_alloc(count_pages());
    return picture != NULL;
}

void canvas_end() {
    pages_free(picture, count_pages());
    picture = NULL;
}

int canvas_width() {
    return screen.width;
}

int canvas_height() {
    return screen.height;
}

// The CPU has fast instructions for whole pixels too.
static void fill_pixels(uint32_t* to, uint32_t color, uint64_t count) {
    __asm__ volatile ("rep stosl" : "+D"(to), "+c"(count) : "a"(color) : "memory");
}

static void copy_pixels(uint32_t* to, const uint32_t* from, uint64_t count) {
    __asm__ volatile ("rep movsl" : "+D"(to), "+S"(from), "+c"(count) : : "memory");
}

// Leave out what is outside the screen. False if nothing is left.
static bool clip(int* x, int* y, int* width, int* height) {
    if (*x < 0) {
        *width += *x;
        *x = 0;
    }
    if (*y < 0) {
        *height += *y;
        *y = 0;
    }
    if (*width > (int) screen.width - *x) {
        *width = (int) screen.width - *x;
    }
    if (*height > (int) screen.height - *y) {
        *height = (int) screen.height - *y;
    }
    return *width > 0 && *height > 0;
}

void canvas_fill(int x, int y, int width, int height, uint32_t color) {
    if (!clip(&x, &y, &width, &height)) {
        return;
    }
    for (int row = y; row < y + height; row++) {
        fill_pixels(&picture[(uint64_t) row * screen.width + x], color, width);
    }
}

void canvas_char(int x, int y, const uint8_t rows[FONT_HEIGHT], uint32_t color, uint32_t background) {
    if (x < 0 || y < 0 || x + FONT_WIDTH > (int) screen.width || y + FONT_HEIGHT > (int) screen.height) {
        return;
    }

    uint32_t* pixels = &picture[(uint64_t) y * screen.width + x];
    for (int row = 0; row < FONT_HEIGHT; row++) {
        uint8_t bits = rows[row];

        for (int column = 0; column < FONT_WIDTH; column++) {
            pixels[column] = bits & 0x80 ? color : background;
            bits <<= 1;
        }
        pixels += screen.width;
    }
}

void canvas_text(int x, int y, const char* text, Font font, uint32_t color, uint32_t background) {
    for (; *text != '\0'; text++) {
        canvas_char(x, y, font[(uint8_t) *text], color, background);
        x += FONT_WIDTH;
    }
}

// Put the pointer's pixels over a row that is about to be shown.
static void add_pointer(uint32_t* pixels, int x, int y, int width) {
    const char* shape = pointer[y - pointer_y];

    for (int i = 0; i < POINTER_WIDTH; i++) {
        int place = pointer_x + i - x;
        if (place >= 0 && place < width && shape[i] != ' ') {
            pixels[place] = shape[i] == 'X' ? 0x000000 : 0xFFFFFF;
        }
    }
}

void canvas_show(int x, int y, int width, int height) {
    static uint32_t pixels[MAX_ROW];

    if (!clip(&x, &y, &width, &height)) {
        return;
    }
    for (int row = y; row < y + height; row++) {
        const uint32_t* from = &picture[(uint64_t) row * screen.width + x];

        if (has_pointer && row >= pointer_y && row < pointer_y + POINTER_HEIGHT) {
            copy_pixels(pixels, from, width);
            add_pointer(pixels, x, row, width);
            from = pixels;
        }
        copy_pixels(&screen.memory[(uint64_t) row * screen.row_length + x], from, width);
    }
}

void canvas_hide_pointer() {
    if (has_pointer) {
        has_pointer = false;
        canvas_show(pointer_x, pointer_y, POINTER_WIDTH, POINTER_HEIGHT);
    }
}

void canvas_move_pointer(int x, int y) {
    int old_x = pointer_x;
    int old_y = pointer_y;
    bool had_pointer = has_pointer;

    // the new one first, so that it is never completely gone
    pointer_x = x;
    pointer_y = y;
    has_pointer = true;
    canvas_show(x, y, POINTER_WIDTH, POINTER_HEIGHT);
    if (had_pointer) {
        canvas_show(old_x, old_y, POINTER_WIDTH, POINTER_HEIGHT);
    }
}
