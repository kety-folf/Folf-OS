#include "desktop.h"
#include "canvas.h"
#include "game.h"
#include "graphics.h"
#include "mouse.h"
#include "print.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "version.h"
#include "vga.h"

#include <stddef.h>
#include <stdint.h>

#define TEXT_TIME 15 // ms between looking for new text
#define BLINK_TIME 500

#define COLOR_DESKTOP 0x1F6F78
#define COLOR_WINDOW 0xC0C0C0
#define COLOR_LIGHT 0xFFFFFF
#define COLOR_SHADOW 0x707070
#define COLOR_EDGE 0x000000
#define COLOR_TITLE 0x8A3B12
#define COLOR_TITLE_TEXT 0xFFFFFF

// The window around the command line
#define BORDER 4
#define TITLE_HEIGHT 24
#define TEXT_WIDTH (VGA_WIDTH * FONT_WIDTH)
#define TEXT_HEIGHT (VGA_HEIGHT * FONT_HEIGHT)
#define WINDOW_WIDTH (TEXT_WIDTH + 2 * BORDER)
#define WINDOW_HEIGHT (TEXT_HEIGHT + TITLE_HEIGHT + 2 * BORDER)
#define BUTTON_SIZE 18
#define BUTTON_MARGIN ((TITLE_HEIGHT - BUTTON_SIZE) / 2)

static const uint32_t colors[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

static bool is_running = false;
static volatile bool is_end_wanted;
static uint8_t normal_font[256][FONT_HEIGHT];

static int window_x;
static int window_y;
static int mouse_x;
static int mouse_y;
static bool is_button_down; // the mouse was pressed on the close button

// What is in the window now: each cell, and CELL_CURSOR if the cursor is there.
#define CELL_CURSOR (1 << 16)
#define CELL_UNKNOWN UINT32_MAX
static uint32_t shown[VGA_HEIGHT][VGA_WIDTH];
static uint32_t shown_font;

// ---- Drawing ----

// A box that seems to stand out, or to be pressed in.
static void draw_box(int x, int y, int width, int height, bool is_pressed) {
    uint32_t top = is_pressed ? COLOR_SHADOW : COLOR_LIGHT;
    uint32_t bottom = is_pressed ? COLOR_LIGHT : COLOR_SHADOW;

    canvas_fill(x, y, width, height, COLOR_WINDOW);
    canvas_fill(x, y, width, 1, top);
    canvas_fill(x, y, 1, height, top);
    canvas_fill(x, y + height - 1, width, 1, bottom);
    canvas_fill(x + width - 1, y, 1, height, bottom);
}

static int button_x() {
    return window_x + WINDOW_WIDTH - BORDER - BUTTON_MARGIN - BUTTON_SIZE;
}

static int button_y() {
    return window_y + BORDER + BUTTON_MARGIN;
}

static void draw_button(bool is_pressed) {
    int x = button_x();
    int y = button_y();
    int move = is_pressed ? 1 : 0;

    draw_box(x, y, BUTTON_SIZE, BUTTON_SIZE, is_pressed);
    for (int i = 0; i < 8; i++) {
        canvas_fill(x + 5 + i + move, y + 5 + i + move, 2, 1, COLOR_EDGE);
        canvas_fill(x + 12 - i + move, y + 5 + i + move, 2, 1, COLOR_EDGE);
    }
}

static void draw_desktop() {
    static const char hint[] = "To go back to the text screen, click the X or type: desktop";
    int bar_y = canvas_height() - 28;

    canvas_fill(0, 0, canvas_width(), canvas_height(), COLOR_DESKTOP);

    canvas_fill(window_x - 1, window_y - 1, WINDOW_WIDTH + 2, WINDOW_HEIGHT + 2, COLOR_EDGE);
    draw_box(window_x, window_y, WINDOW_WIDTH, WINDOW_HEIGHT, false);
    canvas_fill(window_x + BORDER, window_y + BORDER, TEXT_WIDTH, TITLE_HEIGHT, COLOR_TITLE);
    canvas_text(window_x + BORDER + 8, window_y + BORDER + (TITLE_HEIGHT - FONT_HEIGHT) / 2, "Command line",
        normal_font, COLOR_TITLE_TEXT, COLOR_TITLE);
    draw_button(false);

    draw_box(0, bar_y, canvas_width(), 28, false);
    canvas_text(8, bar_y + 6, hint, normal_font, COLOR_EDGE, COLOR_WINDOW);
    canvas_text(canvas_width() - 8 - (int) strlen("Folf-OS " SYSTEM_VERSION) * FONT_WIDTH, bar_y + 6, "Folf-OS " SYSTEM_VERSION,
        normal_font, COLOR_EDGE, COLOR_WINDOW);
}

static void draw_cell(int column, int row, uint32_t cell, Font font) {
    int x = window_x + BORDER + column * FONT_WIDTH;
    int y = window_y + BORDER + TITLE_HEIGHT + row * FONT_HEIGHT;
    uint32_t color = colors[cell >> 8 & 15];

    canvas_char(x, y, font[cell & 0xFF], color, colors[cell >> 12 & 15]);
    if (cell & CELL_CURSOR) {
        canvas_fill(x, y + FONT_HEIGHT - 3, FONT_WIDTH, 2, color);
    }
}

// Draw the cells that changed since the last time.
static void draw_text(bool is_cursor_visible) {
    struct VgaPicture picture;

    vga_get_picture(&picture);
    if (picture.font_version != shown_font) {
        memset(shown, 0xFF, sizeof(shown));
        shown_font = picture.font_version;
    }

    for (int row = 0; row < VGA_HEIGHT; row++) {
        int first = VGA_WIDTH;
        int last = -1;

        for (int column = 0; column < VGA_WIDTH; column++) {
            int place = row * VGA_WIDTH + column;
            uint32_t cell = picture.cells[place] | (is_cursor_visible && place == picture.cursor ? CELL_CURSOR : 0);

            if (cell != shown[row][column]) {
                shown[row][column] = cell;
                draw_cell(column, row, cell, picture.font);
                first = first < column ? first : column;
                last = column;
            }
        }
        if (last >= first) {
            canvas_show(window_x + BORDER + first * FONT_WIDTH, window_y + BORDER + TITLE_HEIGHT + row * FONT_HEIGHT,
                (last - first + 1) * FONT_WIDTH, FONT_HEIGHT);
        }
    }
}

// ---- The mouse ----

static int limit(int value, int end) {
    return value < 0 ? 0 : value >= end ? end - 1 : value;
}

static bool is_on_button() {
    return mouse_x >= button_x() && mouse_x < button_x() + BUTTON_SIZE && mouse_y >= button_y() && mouse_y < button_y() + BUTTON_SIZE;
}

static void handle_mouse() {
    struct MouseChange change;

    if (!mouse_take_change(&change)) {
        return;
    }
    mouse_x = limit(mouse_x + change.x, canvas_width());
    mouse_y = limit(mouse_y + change.y, canvas_height());
    canvas_move_pointer(mouse_x, mouse_y);

    // like everywhere, it only counts if the button is also released there
    if (change.was_clicked && is_on_button()) {
        is_button_down = true;
        draw_button(true);
        canvas_show(button_x(), button_y(), BUTTON_SIZE, BUTTON_SIZE);
    }
    if (is_button_down && !change.is_down) {
        is_button_down = false;
        draw_button(false);
        canvas_show(button_x(), button_y(), BUTTON_SIZE, BUTTON_SIZE);
        is_end_wanted |= is_on_button();
    }
}

// ---- Starting and ending ----

// The desktop's own task
static void run() {
    uint64_t text_time = 0;

    while (!is_end_wanted) {
        uint64_t now = timer_ms();

        handle_mouse();
        if (now - text_time >= TEXT_TIME) {
            text_time = now;
            draw_text(now / BLINK_TIME % 2 == 0);
        }
        timer_rest();
    }

    mouse_stop();
    graphics_end();
    vga_use_memory(false);
    canvas_end();
    is_running = false;
    game_switch(); // a game may have been in the window
}

// Returns what is wrong, or NULL.
static const char* start() {
    struct Graphics graphics;
    struct Task* task = tasks_new();

    if (task == NULL) {
        return "too many programs are running";
    }

    vga_read_font(normal_font);
    vga_use_memory(true);
    if (!graphics_start(&graphics)) {
        vga_use_memory(false);
        return "this computer has no suitable graphics mode";
    }
    if (!canvas_start(&graphics)) {
        graphics_end();
        vga_use_memory(false);
        return "not enough memory";
    }

    is_running = true;
    window_x = (canvas_width() - WINDOW_WIDTH) / 2;
    window_y = (canvas_height() - WINDOW_HEIGHT) / 3;
    mouse_x = canvas_width() / 2;
    mouse_y = canvas_height() / 2;
    is_button_down = false;
    is_end_wanted = false;
    memset(shown, 0xFF, sizeof(shown));
    draw_desktop();
    canvas_show(0, 0, canvas_width(), canvas_height());
    if (mouse_start()) {
        canvas_move_pointer(mouse_x, mouse_y);
    } else {
        print_str("No mouse was found, but the keyboard works.\n");
    }

    memcpy(task->name, "desktop", sizeof("desktop"));
    task->is_system = true;
    tasks_start(task, run);
    return NULL;
}

void command_desktop(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (is_running) {
        is_end_wanted = true;
        while (is_running) {
            timer_rest();
        }
        return;
    }

    const char* problem = start();
    if (problem != NULL) {
        print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
        print_str("Can't start the desktop: ");
        print_str(problem);
        print_newline();
        print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    }
}

void desktop_show_crash() {
    struct VgaPicture picture;

    if (!is_running) {
        return;
    }
    vga_get_picture(&picture);
    canvas_hide_pointer();
    canvas_fill(0, 0, canvas_width(), canvas_height(), colors[PRINT_COLOR_RED]);
    for (int place = 0; place < VGA_WIDTH * VGA_HEIGHT; place++) {
        draw_cell(place % VGA_WIDTH, place / VGA_WIDTH, picture.cells[place], normal_font);
    }
    canvas_show(0, 0, canvas_width(), canvas_height());
}
