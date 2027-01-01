#include "gui.h"
#include "canvas.h"
#include "clock.h"
#include "console.h"
#include "crash.h"
#include "graphics.h"
#include "screen_size.h"
#include "string.h"
#include "version.h"
#include "vga.h"

#include <stddef.h>

#define VERSION "Folf-OS " SYSTEM_VERSION
#define VERSION_TOP 4

int mouse_x;
int mouse_y;

static bool is_open = false;
static bool has_mouse;
static char clock_text[CLOCK_TEXT_SIZE];

static bool start(uint32_t size) {
    struct Graphics graphics;

    return graphics_start(&graphics, size) && canvas_start(&graphics);
}

const char* gui_open() {
    struct Graphics graphics;

    if (is_open) {
        return NULL;
    }
    vga_read_font();
    console_move_main(true);
    if (!graphics_start(&graphics, screen_size_wanted())) {
        console_move_main(false);
        return "this computer has no suitable graphics mode";
    }
    if (!canvas_start(&graphics)) {
        graphics_end();
        console_move_main(false);
        return "not enough memory";
    }

    is_open = true;
    gui_update_clock();
    mouse_x = canvas_width() / 2;
    mouse_y = canvas_height() / 2;
    has_mouse = mouse_start();
    return NULL;
}

void gui_close() {
    if (!is_open) {
        return;
    }
    mouse_stop();
    graphics_end();
    is_open = false;
    console_move_main(false);
    canvas_end();
}

bool gui_is_open() {
    return is_open;
}

uint32_t gui_size() {
    return canvas_width() | canvas_height() << 16;
}

void gui_change_size(uint32_t size) {
    uint32_t old = gui_size();

    canvas_end();
    if (!start(size) && !start(old)) {
        crash("The screen can't be used any more");
    }
    mouse_x = limit(mouse_x, 0, canvas_width() - 1);
    mouse_y = limit(mouse_y, 0, canvas_height() - 1);
}

bool gui_has_mouse() {
    return has_mouse;
}

bool gui_take_mouse(struct MouseChange* change) {
    if (!mouse_take_change(change)) {
        return false;
    }
    has_mouse = true; // one with USB can come at any time
    mouse_x = limit(mouse_x + change->x, 0, canvas_width() - 1);
    mouse_y = limit(mouse_y + change->y, 0, canvas_height() - 1);
    return true;
}

void gui_draw_box(struct Area area, bool is_pressed) {
    uint32_t top = is_pressed ? COLOR_SHADOW : COLOR_LIGHT;
    uint32_t bottom = is_pressed ? COLOR_LIGHT : COLOR_SHADOW;

    canvas_fill(area.x, area.y, area.width, area.height, COLOR_FACE);
    canvas_fill(area.x, area.y, area.width, 1, top);
    canvas_fill(area.x, area.y, 1, area.height, top);
    canvas_fill(area.x, area.y + area.height - 1, area.width, 1, bottom);
    canvas_fill(area.x + area.width - 1, area.y, 1, area.height, bottom);
}

struct Area gui_version_area() {
    int width = (sizeof(VERSION) - 1) * FONT_WIDTH + 1; // with the shadow

    return (struct Area) { (canvas_width() - width) / 2, VERSION_TOP, width, FONT_HEIGHT + 1 };
}

// With a shadow, because the background can have any color.
void gui_draw_version() {
    struct Area area = gui_version_area();

    canvas_text_only(area.x + 1, area.y + 1, VERSION, vga_font(), 0x000000);
    canvas_text_only(area.x, area.y, VERSION, vga_font(), 0xFFFFFF);
}

bool gui_update_clock() {
    char text[CLOCK_TEXT_SIZE];

    clock_to_text(clock_ms(), text);
    if (strcmp(text, clock_text) == 0) {
        return false;
    }
    memcpy(clock_text, text, sizeof(text));
    return true;
}

void gui_draw_clock(struct Area bar) {
    int margin = (CLOCK_WIDTH - (int) strlen(clock_text) * FONT_WIDTH) - 8; // at the right end

    gui_draw_label((struct Area) { bar.x + bar.width - CLOCK_WIDTH + margin, bar.y, CLOCK_WIDTH - margin, bar.height }, 0, clock_text,
        COLOR_EDGE, COLOR_FACE);
}

void gui_draw_label(struct Area area, int margin, const char* text, uint32_t color, uint32_t background) {
    char part[96];
    int room = (area.width - 2 * margin) / FONT_WIDTH;
    int length = 0;

    while (length < room && length < (int) sizeof(part) - 1 && text[length] != '\0') {
        part[length] = text[length];
        length++;
    }
    part[length] = '\0';
    canvas_text(area.x + margin, area.y + (area.height - FONT_HEIGHT) / 2, part, vga_font(), color, background);
}
