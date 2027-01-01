#include "text_screen.h"
#include "canvas.h"
#include "console.h"

#include <stddef.h>

// Work for each millisecond, so that the clock is never late
#define CHECKS_PER_TICK 500
#define CELLS_PER_TICK 25

#define BLINK_TICKS 400
#define NUM_CELLS (VGA_WIDTH * VGA_HEIGHT)
#define CELL_CURSOR (1 << 16)
#define CELL_UNKNOWN UINT32_MAX

const uint32_t text_colors[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

static struct Graphics screen;
static volatile bool is_visible = false;
static int scale; // pixels for each pixel of a letter
static uint32_t left;
static uint32_t top;

static uint32_t shown[NUM_CELLS]; // what is on the screen
static uint32_t shown_font;
static int next_cell = 0;
static int ticks = 0;

static void forget_shown() {
    for (int i = 0; i < NUM_CELLS; i++) {
        shown[i] = CELL_UNKNOWN;
    }
}

static void clear() {
    for (uint32_t y = 0; y < screen.height; y++) {
        for (uint32_t x = 0; x < screen.width; x++) {
            ((volatile uint32_t*) screen.memory)[y * screen.row_length + x] = 0;
        }
    }
    forget_shown();
}

void text_screen_start(const struct Graphics* graphics) {
    screen = *graphics;
    scale = screen.width >= 2 * TEXT_SCREEN_MIN_WIDTH && screen.height >= 2 * TEXT_SCREEN_MIN_HEIGHT ? 2 : 1;
    if (screen.width >= 4 * TEXT_SCREEN_MIN_WIDTH && screen.height >= 4 * TEXT_SCREEN_MIN_HEIGHT) {
        scale = 4;
    }
    left = (screen.width - TEXT_SCREEN_MIN_WIDTH * scale) / 2;
    top = (screen.height - TEXT_SCREEN_MIN_HEIGHT * scale) / 2;
    clear();
    is_visible = true;
}

bool text_screen_exists() {
    return screen.memory != NULL;
}

void text_screen_show(bool is_shown) {
    is_visible = false;
    if (is_shown && text_screen_exists()) {
        clear();
        is_visible = true;
    }
}

static void draw_cell(int place, uint32_t cell, const uint8_t rows[VGA_CHARACTER_SIZE]) {
    uint32_t color = text_colors[cell >> 8 & 15];
    uint32_t background = text_colors[cell >> 12 & 15];
    volatile uint32_t* line = screen.memory + (top + place / VGA_WIDTH * FONT_HEIGHT * scale) * screen.row_length
        + left + place % VGA_WIDTH * FONT_WIDTH * scale;

    for (int y = 0; y < FONT_HEIGHT * scale; y++) {
        int row = y / scale;
        bool is_cursor = (cell & CELL_CURSOR) && row >= FONT_HEIGHT - 3 && row < FONT_HEIGHT - 1;
        uint8_t pixels = is_cursor ? 0xFF : rows[row];

        for (int x = 0; x < FONT_WIDTH * scale; x++) {
            line[x] = pixels & (0x80 >> x / scale) ? color : background;
        }
        line += screen.row_length;
    }
}

// Check some cells, and draw those that changed. Returns how many it checked.
static int update(int checks, int cells, bool has_cursor) {
    struct ConsolePicture picture;
    int done = 0;

    console_get_picture(console_main(), &picture);
    if (picture.font_version != shown_font) {
        shown_font = picture.font_version;
        forget_shown();
    }
    while (done < checks && cells > 0) {
        uint32_t cell = picture.cells[next_cell];

        if (has_cursor && next_cell == picture.cursor) {
            cell |= CELL_CURSOR;
        }
        if (cell != shown[next_cell]) {
            shown[next_cell] = cell;
            draw_cell(next_cell, cell, picture.font[cell & 0xFF]);
            cells--;
        }
        next_cell = (next_cell + 1) % NUM_CELLS;
        done++;
    }
    return done;
}

void text_screen_tick() {
    if (is_visible) {
        ticks = (ticks + 1) % (2 * BLINK_TICKS);
        update(CHECKS_PER_TICK, CELLS_PER_TICK, ticks < BLINK_TICKS);
    }
}

void text_screen_update() {
    if (is_visible) {
        update(NUM_CELLS, NUM_CELLS, true);
    }
}
