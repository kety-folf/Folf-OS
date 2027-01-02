#include "desktop.h"
#include "desktop_icons.h"
#include "app_screen.h"
#include "background.h"
#include "built_in.h"
#include "canvas.h"
#include "clipboard.h"
#include "console.h"
#include "fat.h"
#include "graphics.h"
#include "gui.h"
#include "keyboard.h"
#include "linux_calls.h"
#include "location.h"
#include "memory.h"
#include "net.h"
#include "permissions.h"
#include "pixel_windows.h"
#include "print.h"
#include "program.h"
#include "shell.h"
#include "speaker.h"
#include "pages.h"
#include "string.h"
#include "tasks.h"
#include "text_screen.h"
#include "timer.h"
#include "vga.h"

#include <stddef.h>
#include <stdint.h>

#define TEXT_TIME 15 // ms between looking for new text
#define BLINK_TIME 500
#define NOTICE_TIME 6000
#define TRIAL_TIME 20000 // for a new size of the screen
#define LEAVE_TIME 3000 // for programs to close their windows
#define PATIENCE 2000 // with a program that doesn't notice that someone wants to close it

// ---- Windows ----

#define BORDER 4
#define TITLE_HEIGHT 24
#define FRAME_WIDTH (2 * BORDER) // what is around the text
#define FRAME_HEIGHT (2 * BORDER + TITLE_HEIGHT)
#define MIN_COLUMNS 40
#define MIN_ROWS 12
#define BUTTON_SIZE 18
#define BUTTON_MARGIN ((TITLE_HEIGHT - BUTTON_SIZE) / 2)
#define KEEP_VISIBLE 80 // pixels of a window that can't leave the screen
#define CORNER 16 // pixels of an edge that also change the other size
#define DOUBLE_CLICK_TIME 400
#define DRAG_START 6 // pixels before a maximized window comes loose
#define CASCADE 28 // between windows that were opened after each other

#define MAX_TEXT_WINDOWS (MAX_CONSOLES - 1) // with a command line
#define MAX_PIXEL_WINDOWS 48 // of programs that draw every pixel
#define MAX_WINDOWS (MAX_TEXT_WINDOWS + MAX_PIXEL_WINDOWS)
#define TITLE_SIZE 64
#define MIN_PIXELS_WIDTH 96 // or the buttons don't fit
#define MIN_PIXELS_HEIGHT 16

enum WindowState {
    WINDOW_FREE,
    WINDOW_OPEN,
    WINDOW_CLOSING, // not visible, but its programs may still be stopping
    WINDOW_MENU, // of a program. It has no frame, and is on top of everything else.
};

enum WindowPart {
    PART_NONE,
    PART_TITLE,
    PART_MINIMIZE,
    PART_MAXIMIZE,
    PART_CLOSE,
    PART_TEXT,
    PART_EDGE,
};

// The edges of a window, to add together for a corner
#define EDGE_LEFT 1
#define EDGE_RIGHT 2
#define EDGE_TOP 4
#define EDGE_BOTTOM 8

struct Window {
    enum WindowState state;
    bool is_minimized;
    bool is_maximized;
    bool is_full_screen;
    struct Console* console; // this and the task are NULL for windows with pixels
    struct Task* task;
    int x; // may be outside the screen
    int y;
    int width; // of the text. The frame is around it.
    int height;
    struct Area normal; // the same when it is not maximized or on the full screen
    char title[TITLE_SIZE];
    char program[PATH_SIZE]; // what to start with, or empty
    char file[PATH_SIZE]; // what it gets, or empty

    // What was drawn: each cell, and CELL_CURSOR if the cursor is there.
    uint32_t (*cells)[CONSOLE_MAX_COLUMNS];
    int columns;
    int rows;
    bool is_game;
    bool is_resized; // everything must be drawn
    uint32_t font_version;
    uint32_t pixels_version;

    // Only if its program draws every pixel (see pixel_windows.h)
    struct Task* owner; // or NULL
    uint32_t* pixels; // row after row, in the size below. NULL if there was no memory.
    int pixels_width;
    int pixels_height;
    struct PixelWindow limits; // and its pointer
    uint64_t close_time; // when someone wanted to close it, or 0
};

#define CELL_CURSOR (1 << 16)
#define CELL_MARKED (1 << 17) // with the mouse

#define WINDOW_PAGES ((MAX_WINDOWS * sizeof(struct Window) + PAGE_SIZE - 1) / PAGE_SIZE)
#define CELLS_SIZE (CONSOLE_MAX_ROWS * sizeof(uint32_t[CONSOLE_MAX_COLUMNS]))
#define CELL_PAGES ((MAX_TEXT_WINDOWS * CELLS_SIZE + PAGE_SIZE - 1) / PAGE_SIZE)

static struct Window* windows; // stays there once it was needed. Those with text come first.
static uint32_t (*all_cells)[CONSOLE_MAX_COLUMNS];
static struct Window* order[MAX_WINDOWS]; // the open ones, and the last is on top
static int num_open;
static struct Window* menus[MAX_PIXEL_WINDOWS]; // of programs, and the last is on top
static int num_menus;
static int num_started; // since the desktop started

static bool is_running = false;
static volatile bool is_end_wanted;
static volatile enum DesktopEnd wanted_end;
static uint64_t leave_until; // when programs must have closed their windows, or 0
static enum DesktopEnd leave_end; // and what to do then

// What a program wants to open
static volatile bool is_window_wanted;
static char wanted_program[PATH_SIZE];
static char wanted_file[PATH_SIZE];

static struct Window* dragged; // or NULL
static int drag_x; // where in the window it is held
static int drag_y;
static bool is_coming_loose; // it is maximized, and held where drag_x and drag_y are
static struct Window* resized; // or NULL
static int resized_edges;
static struct Area old_size; // and where the mouse was
static int old_mouse_x;
static int old_mouse_y;
static struct Window* clicked_title; // for double clicks
static uint64_t clicked_time;
static int clicked_icon; // on the background, or -1
static uint64_t icon_time;
static bool was_hint_shown; // how to leave the full screen
static struct Window* pressed_window; // whose button is held down, or NULL
static enum WindowPart pressed_part;

// The program that was clicked, until the button is released
static struct Window* held_window; // or NULL, also for an icon
static int press_x;
static int press_y;
static bool is_dragging_files; // see clipboard.h for which ones

// The mouse and the keys for windows with pixels
static struct Window* hovered_pixels; // where the mouse is, or NULL
static struct Window* grabbed_pixels; // where a button went down, until all are released
static struct Task* grab_owner; // its program, also if the window closed meanwhile
static uint8_t pixel_buttons; // that are down there
static struct Window* keys_window; // or NULL
static bool is_pointer_old; // another shape is needed

// Text that is being marked, in a window whose program doesn't use the mouse
static struct Window* marked_window; // or NULL
static int mark_start; // numbers of cells, as in the window
static int mark_end;

// Text that is being typed, because it was pasted
static struct Window* typed_window; // or NULL
static char* typed_text;
static size_t typed_size;
static size_t typed_done;

// The size of the screen. Programs ask for another one, and run() changes it.
static uint32_t wanted_size; // 0 for no change
static uint32_t size_before; // what to go back to, or 0 if nothing is being tried
static uint64_t trial_end;

// A short message on the bar
static const char* notice;
static uint64_t notice_end;

// ---- The bar and menu ----

#define BAR_HEIGHT 28
#define BAR_MARGIN 3
#define MENU_BUTTON_WIDTH 64
#define TASK_BUTTON_WIDTH 150

#define MENU_WIDTH 232
#define ITEM_HEIGHT 22
#define MAX_ITEMS 28
#define NUM_FIXED_ITEMS 13 // besides the programs

enum Action {
    ACTION_OPEN,
    ACTION_FULL_SCREEN,
    ACTION_EXIT,
    ACTION_SIGN_OUT,
    ACTION_RESTART,
    ACTION_SHUT_DOWN,
};

struct Item {
    enum Action action;
    const char* text; // NULL to show the program
    char program[FAT_NAME_SIZE];
};

static struct Item items[MAX_ITEMS];
static int num_items;
static bool is_menu_open;
static int selected_item; // -1 for none
static int confirmed_item; // chosen once. These close everything, so ask again.

// ---- Which parts of the screen must be drawn again ----

#define MAX_DAMAGE 32
#define MERGE_PIXELS 8192 // drawing this many too much is better than another area

static struct Area damage[MAX_DAMAGE];
static int num_damage;

static bool overlaps(const struct Area* a, const struct Area* b) {
    return a->x < b->x + b->width && b->x < a->x + a->width && a->y < b->y + b->height && b->y < a->y + a->height;
}

static bool contains(const struct Area* outer, const struct Area* inner) {
    return inner->x >= outer->x && inner->x + inner->width <= outer->x + outer->width
        && inner->y >= outer->y && inner->y + inner->height <= outer->y + outer->height;
}

static struct Area join(const struct Area* a, const struct Area* b) {
    int left = a->x < b->x ? a->x : b->x;
    int top = a->y < b->y ? a->y : b->y;
    int right = a->x + a->width > b->x + b->width ? a->x + a->width : b->x + b->width;
    int bottom = a->y + a->height > b->y + b->height ? a->y + a->height : b->y + b->height;

    return (struct Area) { left, top, right - left, bottom - top };
}

// Only call this if they overlap.
static struct Area intersect(const struct Area* a, const struct Area* b) {
    int left = a->x > b->x ? a->x : b->x;
    int top = a->y > b->y ? a->y : b->y;
    int right = a->x + a->width < b->x + b->width ? a->x + a->width : b->x + b->width;
    int bottom = a->y + a->height < b->y + b->height ? a->y + a->height : b->y + b->height;

    return (struct Area) { left, top, right - left, bottom - top };
}

static int count_pixels(const struct Area* area) {
    return area->width * area->height;
}

static void add_damage(struct Area area) {
    for (int i = 0; i < num_damage; i++) {
        struct Area both = join(&damage[i], &area);

        if (num_damage == MAX_DAMAGE || count_pixels(&both) <= count_pixels(&damage[i]) + count_pixels(&area) + MERGE_PIXELS) {
            damage[i] = both;
            return;
        }
    }
    damage[num_damage++] = area;
}

// ---- Where things are ----

static struct Area window_area(const struct Window* window) {
    if (window->state == WINDOW_MENU) {
        return (struct Area) { window->x, window->y, window->width, window->height };
    }
    // with a black line around it
    return (struct Area) { window->x - 1, window->y - 1, window->width + FRAME_WIDTH + 2, window->height + FRAME_HEIGHT + 2 };
}

static struct Area title_area(const struct Window* window) {
    return (struct Area) { window->x + BORDER, window->y + BORDER, window->width, TITLE_HEIGHT };
}

static struct Area text_area(const struct Window* window) {
    if (window->state == WINDOW_MENU) {
        return window_area(window);
    }
    return (struct Area) { window->x + BORDER, window->y + BORDER + TITLE_HEIGHT, window->width, window->height };
}

// The characters in it: where the first one is, and how big each one is. A game
// always has the same number, so those grow with the window.
static struct Area first_cell(const struct Window* window) {
    struct Area text = text_area(window);
    int width = FONT_WIDTH;

    if (!window->is_game) {
        return (struct Area) { text.x, text.y, FONT_WIDTH, FONT_HEIGHT };
    }
    while ((width + 1) * VGA_WIDTH <= text.width && (width + 1) * 2 * VGA_HEIGHT <= text.height) {
        width++;
    }
    return (struct Area) { text.x + (text.width - width * VGA_WIDTH) / 2, text.y + (text.height - 2 * width * VGA_HEIGHT) / 2,
        width, 2 * width };
}

static struct Area button_area(const struct Window* window, enum WindowPart part) {
    int from_right = part == PART_CLOSE ? 1 : part == PART_MAXIMIZE ? 2 : 3;

    return (struct Area) { window->x + BORDER + window->width - from_right * (BUTTON_MARGIN + BUTTON_SIZE),
        window->y + BORDER + BUTTON_MARGIN, BUTTON_SIZE, BUTTON_SIZE };
}

static struct Area bar_area() {
    return (struct Area) { 0, canvas_height() - BAR_HEIGHT, canvas_width(), BAR_HEIGHT };
}

static struct Area menu_button_area() {
    return (struct Area) { BAR_MARGIN, canvas_height() - BAR_HEIGHT + BAR_MARGIN, MENU_BUTTON_WIDTH, BAR_HEIGHT - 2 * BAR_MARGIN };
}

// The bar has a button for each window, in the order of the list, so that they
// don't change places all the time.
static struct Area task_button_area(const struct Window* window) {
    int space = canvas_width() - MENU_BUTTON_WIDTH - CLOCK_WIDTH - 3 * BAR_MARGIN;
    int width = num_open > 0 ? space / num_open : space;
    int place = 0;

    for (const struct Window* other = windows; other < window; other++) {
        place += other->state == WINDOW_OPEN;
    }
    if (width > TASK_BUTTON_WIDTH) {
        width = TASK_BUTTON_WIDTH;
    }
    return (struct Area) { MENU_BUTTON_WIDTH + 2 * BAR_MARGIN + place * width, canvas_height() - BAR_HEIGHT + BAR_MARGIN,
        width - BAR_MARGIN, BAR_HEIGHT - 2 * BAR_MARGIN };
}

static struct Area menu_area() {
    int height = num_items * ITEM_HEIGHT + 2 * BAR_MARGIN;

    return (struct Area) { 0, canvas_height() - BAR_HEIGHT - height, MENU_WIDTH, height };
}

static struct Area item_area(int number) {
    struct Area menu = menu_area();

    return (struct Area) { menu.x + BAR_MARGIN, menu.y + BAR_MARGIN + number * ITEM_HEIGHT, MENU_WIDTH - 2 * BAR_MARGIN, ITEM_HEIGHT };
}

static struct Window* top_window() {
    return num_open > 0 && !order[num_open - 1]->is_minimized ? order[num_open - 1] : NULL;
}

static bool is_bar_visible() {
    return top_window() == NULL || !top_window()->is_full_screen || is_menu_open || notice != NULL;
}

// ---- Drawing ----

static void draw_button(const struct Window* window, enum WindowPart part) {
    struct Area area = button_area(window, part);
    bool is_pressed = pressed_window == window && pressed_part == part;
    int move = is_pressed ? 1 : 0;

    gui_draw_box(area, is_pressed);
    if (part == PART_MINIMIZE) {
        canvas_fill(area.x + 5 + move, area.y + 12 + move, 8, 2, COLOR_EDGE);
        return;
    }
    if (part == PART_MAXIMIZE) {
        // a big window, or a small one to go back
        int size = window->is_maximized ? 7 : 11;
        int x = area.x + (BUTTON_SIZE - size) / 2 + move;
        int y = area.y + (BUTTON_SIZE - size) / 2 + move;

        canvas_fill(x, y, size, size, COLOR_EDGE);
        canvas_fill(x + 1, y + 2, size - 2, size - 3, COLOR_FACE);
        return;
    }
    for (int i = 0; i < 8; i++) {
        canvas_fill(area.x + 5 + i + move, area.y + 5 + i + move, 2, 1, COLOR_EDGE);
        canvas_fill(area.x + 12 - i + move, area.y + 5 + i + move, 2, 1, COLOR_EDGE);
    }
}

static void draw_cell(struct Area place, uint32_t cell, Font font) {
    uint32_t color = text_colors[cell >> 8 & 15];
    uint32_t background = text_colors[cell >> 12 & 15];

    if (place.width == FONT_WIDTH) {
        canvas_char(place.x, place.y, font[cell & 0xFF], color, background);
    } else {
        canvas_big_char(place.x, place.y, place.width, place.height, font[cell & 0xFF], color, background);
    }
    if (cell & CELL_MARKED) {
        uint32_t other = color;

        color = background;
        background = other;
        canvas_char(place.x, place.y, font[cell & 0xFF], color, background);
    }
    if (cell & CELL_CURSOR) {
        canvas_fill(place.x, place.y + FONT_HEIGHT - 3, FONT_WIDTH, 2, color);
    }
}

static void draw_window_text(const struct Window* window, const struct Area* area) {
    struct Area text = text_area(window);
    struct Area cell = first_cell(window);
    struct Area all = { cell.x, cell.y, window->columns * cell.width, window->rows * cell.height };
    struct ConsolePicture picture;
    int left = cell.x;

    // a game that just started may not fit yet
    struct Area visible = intersect(&text, area);
    canvas_set_clip(visible.x, visible.y, visible.width, visible.height);
    if (!contains(&all, area)) {
        canvas_fill(text.x, text.y, text.width, text.height, COLOR_EDGE);
    }
    console_get_picture(window->console, &picture);
    for (int row = 0; row < window->rows; row++) {
        for (int column = 0; column < window->columns; column++) {
            cell.x = left + column * cell.width;
            if (overlaps(&cell, area)) {
                draw_cell(cell, window->cells[row][column], picture.font);
            }
        }
        cell.y += cell.height;
    }
    if (picture.pixels != NULL && window->pixels_version == picture.pixels_version) {
        const struct ConsoleBox* box = &picture.pixels_box;

        canvas_picture(text.x + box->column * FONT_WIDTH, text.y + box->row * FONT_HEIGHT, box->columns * FONT_WIDTH,
            box->rows * FONT_HEIGHT, picture.pixels);
    }
    canvas_set_clip(area->x, area->y, area->width, area->height);
}

// What its program has drawn. A new part may still be missing.
static void draw_pixels(const struct Window* window, const struct Area* area) {
    struct Area text = text_area(window);
    struct Area visible = intersect(&text, area);
    struct Area drawn = { text.x, text.y, window->pixels_width, window->pixels_height };

    canvas_set_clip(visible.x, visible.y, visible.width, visible.height);
    if (window->pixels == NULL || !contains(&drawn, &visible)) {
        canvas_fill(visible.x, visible.y, visible.width, visible.height, COLOR_FACE);
    }
    if (window->pixels != NULL) {
        canvas_picture(text.x, text.y, window->pixels_width, window->pixels_height, window->pixels);
    }
    canvas_set_clip(area->x, area->y, area->width, area->height);
}

static void draw_window(const struct Window* window, const struct Area* area) {
    struct Area outside = window_area(window);
    struct Area title = title_area(window);
    struct Area text = text_area(window);

    // most of the time, only some text has changed
    if (!contains(&text, area)) {
        uint32_t color = window == top_window() ? COLOR_TITLE : COLOR_OTHER_TITLE;
        struct Area label = { title.x, title.y, title.width - 3 * (BUTTON_MARGIN + BUTTON_SIZE), title.height };

        canvas_fill(outside.x, outside.y, outside.width, outside.height, COLOR_EDGE);
        gui_draw_box((struct Area) { window->x, window->y, window->width + FRAME_WIDTH, window->height + FRAME_HEIGHT }, false);
        canvas_fill(title.x, title.y, title.width, title.height, color);
        gui_draw_label(label, 8, window->title, COLOR_TITLE_TEXT, color);
        draw_button(window, PART_MINIMIZE);
        draw_button(window, PART_MAXIMIZE);
        draw_button(window, PART_CLOSE);
    }
    if (!overlaps(&text, area)) {
        return;
    }
    if (window->owner != NULL) {
        draw_pixels(window, area);
    } else {
        draw_window_text(window, area);
    }
}

static void draw_bar() {
    struct Area bar = bar_area();

    gui_draw_box(bar, false);
    gui_draw_box(menu_button_area(), is_menu_open);
    gui_draw_label(menu_button_area(), 16, "Menu", COLOR_EDGE, COLOR_FACE);
    if (notice != NULL) {
        gui_draw_label((struct Area) { MENU_BUTTON_WIDTH + 2 * BAR_MARGIN, bar.y, bar.width - MENU_BUTTON_WIDTH, bar.height }, 8, notice,
            COLOR_EDGE, COLOR_FACE);
        return;
    }
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].state == WINDOW_OPEN) {
            gui_draw_box(task_button_area(&windows[i]), &windows[i] == top_window());
            gui_draw_label(task_button_area(&windows[i]), 8, windows[i].title, COLOR_EDGE, COLOR_FACE);
        }
    }
    gui_draw_clock(bar);
}

static void draw_menu() {
    gui_draw_box(menu_area(), false);
    for (int i = 0; i < num_items; i++) {
        struct Area area = item_area(i);
        uint32_t background = i == selected_item ? COLOR_TITLE : COLOR_FACE;
        uint32_t color = i == selected_item ? COLOR_TITLE_TEXT : COLOR_EDGE;

        canvas_fill(area.x, area.y, area.width, area.height, background);
        // a line above the first one that isn't a program
        if (i > 0 && items[i].action != ACTION_OPEN && items[i - 1].action == ACTION_OPEN) {
            canvas_fill(area.x, area.y, area.width, 1, COLOR_SHADOW);
        }
        gui_draw_label(area, 10, i == confirmed_item ? "Sure? Choose it again" : items[i].text != NULL ? items[i].text : items[i].program,
            color, background);
    }
}

static void draw_area(struct Area area) {
    struct Area bar = bar_area();
    struct Area menu = menu_area();
    int first = num_open;

    canvas_set_clip(area.x, area.y, area.width, area.height);

    // whatever is below a window that covers all of this can't be seen
    for (int i = 0; i < num_open; i++) {
        struct Area place = window_area(order[i]);

        if (!order[i]->is_minimized && contains(&place, &area)) {
            first = i;
        }
    }
    if (first == num_open) {
        struct Area version = gui_version_area();

        background_draw(area.x, area.y, area.width, area.height);
        if (overlaps(&version, &area)) {
            gui_draw_version();
        }
        desktop_icons_draw(&area);
        first = 0;
    }
    for (int i = first; i < num_open; i++) {
        struct Area place = window_area(order[i]);

        if (!order[i]->is_minimized && overlaps(&place, &area)) {
            draw_window(order[i], &area);
        }
    }
    if (is_bar_visible() && overlaps(&bar, &area)) {
        draw_bar();
    }
    for (int i = 0; i < num_menus; i++) {
        struct Area place = window_area(menus[i]);

        if (overlaps(&place, &area)) {
            draw_pixels(menus[i], &area);
        }
    }
    if (is_menu_open && overlaps(&menu, &area)) {
        draw_menu();
    }

    canvas_show(area.x, area.y, area.width, area.height);
}

static void draw_damage() {
    for (int i = 0; i < num_damage; i++) {
        draw_area(damage[i]);
    }
    num_damage = 0;
}

static void show_notice(const char* text) {
    notice = text;
    notice_end = timer_ms() + NOTICE_TIME;
    add_damage(bar_area());
}

// ---- Keeping windows up to date ----

// Copy a name, or as much of it as fits.
static void copy_name(char* to, const char* from, size_t size) {
    size_t length = strlen(from);

    if (length > size - 1) {
        length = size - 1;
    }
    memcpy(to, from, length);
    to[length] = '\0';
}

// The name in a path
static const char* last_name(const char* path) {
    const char* name = path;

    for (; *path != '\0'; path++) {
        name = *path == '/' ? path + 1 : name;
    }
    return name;
}

static void update_title(struct Window* window) {
    const struct Task* task = window->console->foreground;
    const char* title = task != window->task ? task->name : window->program[0] != '\0' ? last_name(window->program) : "Command line";
    char shown[TITLE_SIZE];

    copy_name(shown, built_in_title(title), sizeof(shown));
    if (strcmp(window->title, shown) != 0) {
        memcpy(window->title, shown, sizeof(shown));
        add_damage(title_area(window));
        add_damage(task_button_area(window));
    }
}

static bool is_marked(const struct Window* window, int cell) {
    int first = mark_start < mark_end ? mark_start : mark_end;
    int last = mark_start < mark_end ? mark_end : mark_start;

    return window == marked_window && first != last && cell >= first && cell <= last;
}

// Find the cells that changed since the last time.
static void update_text(struct Window* window, bool is_cursor_visible) {
    struct ConsolePicture picture;

    console_get_picture(window->console, &picture);
    bool is_all_new = window->is_resized || picture.columns != window->columns || picture.rows != window->rows
        || picture.is_game != window->is_game || picture.font_version != window->font_version
        || picture.pixels_version != window->pixels_version;
    if (is_all_new && marked_window == window) {
        marked_window = NULL; // the cells have other numbers now
    }
    window->is_resized = false;
    window->columns = picture.columns;
    window->rows = picture.rows;
    window->is_game = picture.is_game;
    window->font_version = picture.font_version;
    window->pixels_version = picture.pixels_version;
    if (is_all_new && !window->is_minimized) {
        add_damage(text_area(window));
    }

    struct Area size = first_cell(window);
    for (int row = 0; row < window->rows; row++) {
        int first = window->columns;
        int last = -1;

        for (int column = 0; column < window->columns; column++) {
            int place = row * picture.stride + column;
            uint32_t cell = picture.cells[place] | (is_cursor_visible && place == picture.cursor ? CELL_CURSOR : 0)
                | (is_marked(window, row * window->columns + column) ? CELL_MARKED : 0);

            if (is_all_new || cell != window->cells[row][column]) {
                window->cells[row][column] = cell;
                first = first < column ? first : column;
                last = column;
            }
        }
        if (last >= first && !is_all_new && !window->is_minimized) {
            add_damage((struct Area) { size.x + first * size.width, size.y + row * size.height, (last - first + 1) * size.width, size.height });
        }
    }
}

static void make_room_for_game(struct Window* window);

static void update_windows(uint64_t now) {
    bool is_blink_on = now / BLINK_TIME % 2 == 0;

    for (int i = 0; i < num_open; i++) {
        if (order[i]->owner != NULL) {
            continue; // its program says when something changes
        }
        update_title(order[i]);
        update_text(order[i], is_blink_on && order[i] == top_window() && !is_menu_open);
        if (order[i]->is_game) {
            make_room_for_game(order[i]);
        }
    }
    if (gui_update_clock()) {
        add_damage(bar_area());
    }
    if (notice != NULL && now >= notice_end) {
        notice = NULL;
        add_damage(bar_area());
    }
}

// ---- Opening, closing and choosing windows ----

void desktop_read_pointer(struct PixelEvent* event) {
    *event = (struct PixelEvent) { .x = mouse_x, .y = mouse_y, .screen_x = mouse_x, .screen_y = mouse_y, .held = keyboard_held(),
        .time = timer_ms() };
    event->buttons = (pixel_buttons & MOUSE_BUTTON_LEFT ? 1 : 0) | (pixel_buttons & MOUSE_BUTTON_MIDDLE ? 2 : 0)
        | (pixel_buttons & MOUSE_BUTTON_RIGHT ? 4 : 0);
}

// Tell a program what happened to its window, or to the screen if that is NULL.
static void tell_program(const struct Task* owner, const struct Window* window, enum PixelEventKind kind, uint32_t key, uint32_t held) {
    struct PixelEvent event;

    desktop_read_pointer(&event);
    event.kind = kind;
    event.key = key;
    event.held = held;
    if (window != NULL) {
        struct Area text = text_area(window);
        bool is_size = kind == PIXELS_RESIZED;
        bool is_place = kind == PIXELS_MOVED_WINDOW;

        event.window = window - windows + 1;
        event.x = is_size ? text.width : is_place ? text.x : mouse_x - text.x;
        event.y = is_size ? text.height : is_place ? text.y : mouse_y - text.y;
    }
    pixel_events_add(owner, &event);
}

static void tell(const struct Window* window, enum PixelEventKind kind) {
    tell_program(window->owner, window, kind, 0, keyboard_held());
}

// Programs close their menus when something else is clicked. That isn't for the program
// that was clicked itself, or NULL.
static void tell_outside(const struct Task* clicked) {
    for (int i = MAX_TEXT_WINDOWS; i < MAX_WINDOWS; i++) {
        const struct Task* owner = windows[i].state != WINDOW_FREE ? windows[i].owner : NULL;
        bool is_told = owner == NULL || owner == clicked;

        for (int other = MAX_TEXT_WINDOWS; other < i; other++) {
            is_told |= windows[other].state != WINDOW_FREE && windows[other].owner == owner;
        }
        if (!is_told) {
            tell_program(owner, NULL, PIXELS_CLICK_OUTSIDE, 0, keyboard_held());
        }
    }
}

// Only one window hears of the keys.
static void update_keys_window(struct Window* window) {
    if (window != keys_window) {
        if (keys_window != NULL) {
            tell(keys_window, PIXELS_LOST_KEYS);
        }
        keyboard_keep_raw(false); // forget those for another window
        keys_window = window;
        if (window != NULL) {
            tell(window, PIXELS_HAS_KEYS);
        }
    }
    keyboard_keep_raw(window != NULL);
}

static void send_raw_keys() {
    struct RawKey key;

    while (keyboard_next_raw(&key)) {
        if (keys_window != NULL) {
            tell_program(keys_window->owner, keys_window, key.is_pressed ? PIXELS_KEY_DOWN : PIXELS_KEY_UP, key.key, key.held);
        }
    }
}

// Give the keys to the window on top. Call after every change of the order.
static void update_focus() {
    struct Window* window = top_window();
    struct Console* console = window != NULL && !is_menu_open ? window->console : NULL;

    if (console_focused() != console) {
        console_focus(console);
        speaker_stop(); // the game that started it is not in front any more
    }
    is_pointer_old = true; // something else can be below it
    keyboard_set_desktop(true, is_menu_open);
    update_keys_window(window != NULL && window->owner != NULL && !is_menu_open ? window : NULL);
}

static int find_place(const struct Window* window) {
    int place = 0;

    while (order[place] != window) {
        place++;
    }
    return place;
}

// Put a window at a place in the order.
static void move_in_order(struct Window* window, int to) {
    int from = find_place(window);

    for (; from < to; from++) {
        order[from] = order[from + 1];
    }
    for (; from > to; from--) {
        order[from] = order[from - 1];
    }
    order[to] = window;
}

static void raise(struct Window* window) {
    struct Window* old = top_window();

    if (old == window) {
        return;
    }
    window->is_minimized = false;
    move_in_order(window, num_open - 1);
    add_damage(window_area(window));
    if (old != NULL) {
        add_damage(title_area(old)); // it gets another color
    }
    add_damage(bar_area());
    update_focus();
}

static void minimize(struct Window* window) {
    window->is_minimized = true;
    move_in_order(window, 0);
    add_damage(window_area(window));
    add_damage(bar_area());
    if (top_window() != NULL) {
        add_damage(title_area(top_window()));
    }
    update_focus();
}

static void stop_typing() {
    memory_free(typed_text);
    typed_text = NULL;
    typed_window = NULL;
}

static void forget(const struct Window* window) {
    held_window = held_window == window ? NULL : held_window;
    marked_window = marked_window == window ? NULL : marked_window;
    dragged = dragged == window ? NULL : dragged;
    resized = resized == window ? NULL : resized;
    clicked_title = clicked_title == window ? NULL : clicked_title;
    pressed_window = pressed_window == window ? NULL : pressed_window;
}

// The same for a window that won't come back.
static void forget_pixels(const struct Window* window) {
    hovered_pixels = hovered_pixels == window ? NULL : hovered_pixels;
    grabbed_pixels = grabbed_pixels == window ? NULL : grabbed_pixels;
    keys_window = keys_window == window ? NULL : keys_window;
}

// ---- Sizes ----

static uint64_t count_pages(int width, int height) {
    return ((uint64_t) width * height * sizeof(uint32_t) + PAGE_SIZE - 1) / PAGE_SIZE;
}

static void free_pixels(struct Window* window) {
    if (window->pixels != NULL) {
        pages_free(window->pixels, count_pages(window->pixels_width, window->pixels_height));
        window->pixels = NULL;
    }
}

#define KEEP_FREE_PAGES 2048 // 8 MB for everything else

// Give a window pixels for its size, and keep what was there. Without enough memory it still
// has the old ones, and the rest stays empty.
static bool resize_pixels(struct Window* window) {
    uint64_t count = count_pages(window->width, window->height);
    uint32_t* old = window->pixels;

    if (old != NULL && window->width == window->pixels_width && window->height == window->pixels_height) {
        return true;
    }
    uint32_t* pixels = pages_available_for_kernel() > count + KEEP_FREE_PAGES ? pages_alloc(count) : NULL;
    if (pixels == NULL) {
        return false;
    }
    for (int y = 0; y < window->height; y++) {
        uint32_t* row = &pixels[(uint64_t) y * window->width];
        int same = old == NULL || y >= window->pixels_height ? 0 : window->width < window->pixels_width ? window->width : window->pixels_width;

        memcpy(row, old + (same > 0 ? (uint64_t) y * window->pixels_width : 0), same * sizeof(uint32_t));
        for (int x = same; x < window->width; x++) {
            row[x] = COLOR_FACE;
        }
    }
    free_pixels(window);
    window->pixels = pixels;
    window->pixels_width = window->width;
    window->pixels_height = window->height;
    return true;
}

// The nearest size that the program and the screen allow. Some windows only grow in steps,
// such as whole letters.
static int fit_pixels(int size, int base, int step, int least, int most, int room) {
    most = most > 0 && most < room ? most : room;
    least = least < most ? least : most;
    size = limit(size, least, most);
    if (step > 1 && size > base) {
        size = base + (size - base) / step * step;
        size += size < least && size + step <= most ? step : 0;
    }
    return size;
}

static int fit_pixels_width(const struct Window* window, int width, int room) {
    const struct PixelWindow* limits = &window->limits;
    int least = limits->least_width > MIN_PIXELS_WIDTH ? limits->least_width : MIN_PIXELS_WIDTH;
    int most = limits->most_width > 0 && limits->most_width < least ? least : limits->most_width;

    return fit_pixels(width, limits->base_width, limits->step_width, least, most, room);
}

static int fit_pixels_height(const struct Window* window, int height, int room) {
    const struct PixelWindow* limits = &window->limits;
    int least = limits->least_height > MIN_PIXELS_HEIGHT ? limits->least_height : MIN_PIXELS_HEIGHT;
    int most = limits->most_height > 0 && limits->most_height < least ? least : limits->most_height;

    return fit_pixels(height, limits->base_height, limits->step_height, least, most, room);
}

static int most_width() {
    return limit(canvas_width() - FRAME_WIDTH, 1, PIXELS_MOST);
}

static int most_height() {
    return limit(canvas_height() - BAR_HEIGHT - FRAME_HEIGHT, 1, PIXELS_MOST);
}

// Some windows always have the same size, and would only get an empty part.
static bool can_grow(const struct Window* window) {
    const struct PixelWindow* limits = &window->limits;

    return window->owner == NULL || ((limits->most_width <= 0 || limits->most_width > limits->least_width)
        && (limits->most_height <= 0 || limits->most_height > limits->least_height));
}

// Put a window where it belongs now, and give its console the right size.
static void place_window(struct Window* window) {
    struct Area place = window->normal;

    if (window->is_full_screen) {
        // so that only the text is on the screen, and not the frame around it
        place = (struct Area) { -BORDER, -BORDER - TITLE_HEIGHT, canvas_width(), canvas_height() };
    } else if (window->is_maximized) {
        place = (struct Area) { 0, 0, canvas_width() - FRAME_WIDTH, canvas_height() - BAR_HEIGHT - FRAME_HEIGHT };
    }

    add_damage(window_area(window));
    bool is_moved = place.x != window->x || place.y != window->y;
    window->x = place.x;
    window->y = place.y;
    if (window->owner != NULL) {
        bool is_resized = place.width != window->width || place.height != window->height;

        window->width = place.width;
        window->height = place.height;
        resize_pixels(window);
        if (is_moved) {
            tell(window, PIXELS_MOVED_WINDOW);
        }
        if (is_resized) {
            tell(window, PIXELS_RESIZED);
        }
    } else if (place.width != window->width || place.height != window->height) {
        window->width = place.width;
        window->height = place.height;
        window->is_resized = true;
        console_resize(window->console, limit(place.width / FONT_WIDTH, MIN_COLUMNS, CONSOLE_MAX_COLUMNS),
            limit(place.height / FONT_HEIGHT, MIN_ROWS, CONSOLE_MAX_ROWS));
        if (window->console->foreground != NULL) {
            tasks_interrupt_group(window->console->foreground, SIGNAL_WINDOW); // Linux programs draw it again
        }
        update_text(window, false); // or the old rows and columns would be drawn
    }
    add_damage(window_area(window));
    add_damage(bar_area());
}

static void toggle_maximized(struct Window* window) {
    if (!can_grow(window)) {
        return;
    }
    if (window->is_full_screen) {
        window->is_full_screen = false;
    } else {
        window->is_maximized = !window->is_maximized;
    }
    forget(window);
    place_window(window);
}

static void toggle_full_screen(struct Window* window) {
    if (!can_grow(window)) {
        return;
    }
    window->is_full_screen = !window->is_full_screen;
    forget(window);
    place_window(window);
    if (window->is_full_screen && !was_hint_shown) {
        was_hint_shown = true;
        show_notice("Press Alt+Enter to leave the full screen.");
    }
}

static int min_width(const struct Window* window) {
    return (window->is_game ? VGA_WIDTH : MIN_COLUMNS) * FONT_WIDTH;
}

static int min_height(const struct Window* window) {
    return (window->is_game ? VGA_HEIGHT : MIN_ROWS) * FONT_HEIGHT;
}

// A game started in a window that is too small for it.
static void make_room_for_game(struct Window* window) {
    struct Area* normal = &window->normal;

    if (normal->width >= min_width(window) && normal->height >= min_height(window)) {
        return;
    }
    normal->width = normal->width > min_width(window) ? normal->width : min_width(window);
    normal->height = normal->height > min_height(window) ? normal->height : min_height(window);
    normal->x = limit(normal->x, 0, canvas_width() - normal->width - FRAME_WIDTH);
    normal->y = limit(normal->y, 0, canvas_height() - BAR_HEIGHT - normal->height - FRAME_HEIGHT);
    resized = resized == window ? NULL : resized;
    place_window(window);
}

// Make a window disappear. What runs in it still has to end.
static void hide(struct Window* window) {
    add_damage(window_area(window));
    forget(window);
    move_in_order(window, num_open - 1);
    num_open--;
    window->state = WINDOW_CLOSING;
    if (typed_window == window) {
        stop_typing();
    }
    add_damage(bar_area());
    if (top_window() != NULL) {
        add_damage(title_area(top_window()));
    }
    update_focus();
}

static void hide_menu(struct Window* window) {
    int place = 0;

    while (menus[place] != window) {
        place++;
    }
    add_damage(window_area(window));
    num_menus--;
    for (; place < num_menus; place++) {
        menus[place] = menus[place + 1];
    }
}

// Nothing has to end first, because its program goes on.
static void remove_pixels(struct Window* window) {
    forget_pixels(window);
    if (window->state == WINDOW_MENU) {
        hide_menu(window);
    } else {
        hide(window);
    }
    pixel_events_forget(window->owner, window - windows + 1);
    free_pixels(window);
    window->owner = NULL;
    window->state = WINDOW_FREE;
}

static void close_window(struct Window* window) {
    if (window->owner != NULL) {
        window->owner->is_stop_wanted = true;
        remove_pixels(window);
        return;
    }
    window->console->is_closing = true;
    hide(window);
}

// Its program closes it. Only one that doesn't even look at what happens is stopped.
static void ask_pixels_to_close(struct Window* window) {
    uint64_t now = timer_ms();

    if (pixel_events_has(window->owner, window - windows + 1, PIXELS_ASK_CLOSE)) {
        if (now - window->close_time > PATIENCE) {
            window->owner->is_stop_wanted = true;
        }
        return;
    }
    window->close_time = now;
    tell(window, PIXELS_ASK_CLOSE);
}

// A program with something that isn't saved asks about it, and then ends itself. If it doesn't
// even notice, the window closes the next time. Returns false if it was closed.
static bool ask_to_close(struct Window* window) {
    struct Console* console = window->console;

    if (window->owner != NULL) {
        ask_pixels_to_close(window);
        return true;
    }
    if (!console->foreground->wants_to_close || console->is_close_waiting) {
        close_window(window);
        return false;
    }
    console->is_close_waiting = true;
    raise(window);
    return true;
}

// Before all windows close: does a program have something to ask?
static bool ask_all_to_close() {
    for (int i = num_open - 1; i >= 0; i--) {
        const struct Console* console = order[i]->console;

        if (console != NULL && console->foreground->wants_to_close && !console->is_close_waiting) {
            return ask_to_close(order[i]);
        }
    }
    return false;
}

#define ANSWER_TIME 60000 // ms. If someone wants to leave again within it, that is the answer.

// The same for windows with pixels, which takes a moment. Returns false if there is nothing
// to wait for.
static bool ask_pixels_before_leaving(enum DesktopEnd end) {
    uint64_t now = timer_ms();
    bool is_asked = false;

    for (int i = num_open - 1; i >= 0; i--) {
        if (order[i]->owner != NULL && (order[i]->close_time == 0 || now - order[i]->close_time > ANSWER_TIME)) {
            ask_pixels_to_close(order[i]);
            is_asked = true;
        }
    }
    leave_until = is_asked ? now + LEAVE_TIME : 0;
    leave_end = end;
    return is_asked;
}

static void check_leaving() {
    bool is_done = true;

    if (leave_until == 0) {
        return;
    }
    for (int i = 0; i < num_open; i++) {
        is_done &= order[i]->owner == NULL;
    }
    if (is_done) {
        leave_until = 0;
        desktop_end(leave_end);
    } else if (timer_ms() >= leave_until) {
        leave_until = 0;
        show_notice("A program is still open. Close it first, or choose that again.");
    }
}

// Clean up after windows whose command line has ended. Returns how many are left.
static int collect_ended() {
    int count = 0;

    for (int i = 0; i < MAX_TEXT_WINDOWS; i++) {
        struct Window* window = &windows[i];

        if (window->state != WINDOW_FREE && window->task->state == TASK_ENDED) {
            if (window->state == WINDOW_OPEN) {
                hide(window);
            }
            tasks_free(window->task);
            console_release(window->console);
            window->state = WINDOW_FREE;
        }
        count += window->state != WINDOW_FREE;
    }

    return count;
}

// The task of each window starts here.
static void run_window() {
    for (int i = 0; i < MAX_TEXT_WINDOWS; i++) {
        if (windows[i].state != WINDOW_FREE && windows[i].task == tasks_current()) {
            shell_run_window(windows[i].program, windows[i].file);
            return;
        }
    }
}

static void open_window(const char* program, const char* file) {
    struct Window* window = windows;
    const char* name = last_name(program);

    while (window < windows + MAX_TEXT_WINDOWS && window->state != WINDOW_FREE) {
        window++;
    }
    struct Console* console = window < windows + MAX_TEXT_WINDOWS ? console_open() : NULL;
    if (console == NULL) {
        show_notice("There are too many windows. Close one first.");
        return;
    }
    struct Task* task = tasks_new();
    if (task == NULL) {
        console_release(console);
        show_notice("Too many programs are running. Stop one first.");
        return;
    }

    int step = num_started++ % 6;
    memset(window, 0, sizeof(*window));
    window->cells = all_cells + (window - windows) * CONSOLE_MAX_ROWS;
    window->state = WINDOW_OPEN;
    window->console = console;
    window->task = task;
    window->normal.width = VGA_WIDTH * FONT_WIDTH;
    window->normal.height = VGA_HEIGHT * FONT_HEIGHT;
    window->normal.x = (canvas_width() - window->normal.width - FRAME_WIDTH) / 4 + step * CASCADE;
    window->normal.y = 24 + step * CASCADE;
    window->x = window->normal.x;
    window->y = window->normal.y;
    window->width = window->normal.width;
    window->height = window->normal.height;
    window->is_resized = true;
    copy_name(window->program, program, sizeof(window->program));
    copy_name(window->file, file, sizeof(window->file));
    copy_name(window->title, name[0] != '\0' ? name : "Command line", sizeof(window->title));

    memcpy(task->name, "window", sizeof("window"));
    task->is_system = true;
    tasks_start(task, run_window);
    task->console = console;
    console->owner = task;
    console->foreground = task;

    if (top_window() != NULL) {
        add_damage(title_area(top_window()));
    }
    order[num_open++] = window;
    update_text(window, false);
    add_damage(window_area(window));
    add_damage(bar_area());
    update_focus();
}

bool desktop_open_window(const char* program, const char* file) {
    // only the desktop itself changes its windows
    while (is_running && is_window_wanted && !tasks_current()->is_stop_wanted) {
        timer_rest();
    }
    if (!is_running || tasks_current()->is_stop_wanted) {
        return false;
    }
    copy_name(wanted_program, program, sizeof(wanted_program));
    copy_name(wanted_file, file, sizeof(wanted_file));
    is_window_wanted = true;
    return true;
}

// ---- Windows with pixels ----

static int read_limit(int size) {
    return limit(size, 0, PIXELS_MOST);
}

static void set_limits(struct Window* window, const struct PixelWindow* wanted) {
    window->limits.least_width = read_limit(wanted->least_width);
    window->limits.least_height = read_limit(wanted->least_height);
    window->limits.most_width = read_limit(wanted->most_width);
    window->limits.most_height = read_limit(wanted->most_height);
    window->limits.base_width = read_limit(wanted->base_width);
    window->limits.base_height = read_limit(wanted->base_height);
    window->limits.step_width = read_limit(wanted->step_width);
    window->limits.step_height = read_limit(wanted->step_height);
}

static void set_title(struct Window* window, const struct PixelWindow* wanted) {
    memcpy(window->title, wanted->title, sizeof(window->title));
    window->title[sizeof(window->title) - 1] = '\0';
}

// The title always stays on the screen.
static void set_pixels_place(struct Window* window, int x, int y) {
    window->normal.x = limit(limit(x, -PIXELS_MOST, 2 * PIXELS_MOST) - BORDER, KEEP_VISIBLE - window->normal.width - FRAME_WIDTH, canvas_width() - KEEP_VISIBLE);
    window->normal.y = limit(limit(y, -PIXELS_MOST, 2 * PIXELS_MOST) - BORDER - TITLE_HEIGHT, 0, canvas_height() - BAR_HEIGHT - TITLE_HEIGHT - BORDER);
}

static void tell_result(const struct Window* window, struct PixelWindow* wanted) {
    struct Area text = text_area(window);

    wanted->x = text.x;
    wanted->y = text.y;
    wanted->width = text.width;
    wanted->height = text.height;
}

int desktop_open_pixels(struct Task* owner, struct PixelWindow* wanted) {
    struct Window* window = windows + MAX_TEXT_WINDOWS;
    bool is_menu = wanted->flags & PIXELS_MENU;

    while (window < windows + MAX_WINDOWS && window->state != WINDOW_FREE) {
        window++;
    }
    if (!is_running || is_end_wanted || window == windows + MAX_WINDOWS) {
        return 0;
    }
    memset(window, 0, sizeof(*window));
    window->owner = owner;
    window->limits.pointer = wanted->pointer;
    set_limits(window, wanted);
    set_title(window, wanted);
    window->normal.width = is_menu ? limit(wanted->width, 1, PIXELS_MOST) : fit_pixels_width(window, wanted->width, most_width());
    window->normal.height = is_menu ? limit(wanted->height, 1, PIXELS_MOST) : fit_pixels_height(window, wanted->height, most_height());
    if (is_menu) {
        window->normal.x = limit(wanted->x, -PIXELS_MOST, 2 * PIXELS_MOST);
        window->normal.y = limit(wanted->y, -PIXELS_MOST, 2 * PIXELS_MOST);
    } else if (wanted->x == PIXELS_ANYWHERE) {
        int step = num_started++ % 6;

        window->normal.x = limit((canvas_width() - window->normal.width - FRAME_WIDTH) / 4 + step * CASCADE, 0,
            limit(canvas_width() - window->normal.width - FRAME_WIDTH, 0, canvas_width()));
        window->normal.y = limit(24 + step * CASCADE, 0, limit(canvas_height() - BAR_HEIGHT - window->normal.height - FRAME_HEIGHT, 0, canvas_height()));
    } else {
        set_pixels_place(window, wanted->x, wanted->y);
    }
    window->x = window->normal.x;
    window->y = window->normal.y;
    window->width = window->normal.width;
    window->height = window->normal.height;
    if (!resize_pixels(window)) {
        window->owner = NULL;
        return 0;
    }

    if (is_menu) {
        window->state = WINDOW_MENU;
        menus[num_menus++] = window;
    } else {
        if (top_window() != NULL) {
            add_damage(title_area(top_window()));
        }
        window->state = WINDOW_OPEN;
        order[num_open++] = window;
        add_damage(bar_area());
        update_focus();
    }
    add_damage(window_area(window));
    tell_result(window, wanted);
    return window - windows + 1;
}

static struct Window* find_pixels_of(const struct Task* owner, uint64_t number) {
    struct Window* window = number > MAX_TEXT_WINDOWS && number <= MAX_WINDOWS ? &windows[number - 1] : NULL;

    return window != NULL && is_running && window->state != WINDOW_FREE && window->owner == owner ? window : NULL;
}

static void raise_menu(struct Window* window) {
    hide_menu(window);
    menus[num_menus++] = window;
}

bool desktop_change_pixels(const struct Task* owner, uint64_t number, struct PixelWindow* wanted, uint32_t what) {
    struct Window* window = find_pixels_of(owner, number);

    if (window == NULL) {
        return false;
    }
    bool is_menu = window->state == WINDOW_MENU;
    if (what & PIXELS_LIMITS) {
        set_limits(window, wanted);
    }
    if (what & PIXELS_SIZE) {
        window->normal.width = is_menu ? limit(wanted->width, 1, PIXELS_MOST) : fit_pixels_width(window, wanted->width, most_width());
        window->normal.height = is_menu ? limit(wanted->height, 1, PIXELS_MOST) : fit_pixels_height(window, wanted->height, most_height());
    }
    if (what & PIXELS_PLACE && is_menu) {
        window->normal.x = limit(wanted->x, -PIXELS_MOST, 2 * PIXELS_MOST);
        window->normal.y = limit(wanted->y, -PIXELS_MOST, 2 * PIXELS_MOST);
    } else if (what & PIXELS_PLACE) {
        set_pixels_place(window, wanted->x, wanted->y);
    }
    if (what & (PIXELS_PLACE | PIXELS_SIZE) && !window->is_maximized && !window->is_full_screen) {
        // the program gets the result now, so it needs no events for it
        add_damage(window_area(window));
        window->x = window->normal.x;
        window->y = window->normal.y;
        window->width = window->normal.width;
        window->height = window->normal.height;
        resize_pixels(window);
        add_damage(window_area(window));
    }
    if (what & PIXELS_TITLE && !is_menu) {
        set_title(window, wanted);
        add_damage(title_area(window));
        add_damage(task_button_area(window));
    }
    if (what & PIXELS_POINTER) {
        window->limits.pointer = wanted->pointer;
        is_pointer_old = true;
    }
    if (what & PIXELS_RAISE) {
        if (is_menu) {
            raise_menu(window);
        } else {
            raise(window);
        }
    }
    tell_result(window, wanted);
    return true;
}

bool desktop_show_pixels(const struct Task* owner, uint64_t number, const struct PixelPart* part) {
    const struct Window* window = find_pixels_of(owner, number);

    if (window == NULL) {
        return false;
    }
    if (part->x >= window->pixels_width || part->y >= window->pixels_height || part->x <= -part->width || part->y <= -part->height) {
        return true; // it just became smaller
    }
    struct Area area = { part->x, part->y, part->width, part->height };
    struct Area all = { 0, 0, window->pixels_width, window->pixels_height };
    struct Area new = intersect(&area, &all);
    struct Area text = text_area(window);

    for (int y = new.y; y < new.y + new.height; y++) {
        memcpy(&window->pixels[(uint64_t) y * window->pixels_width + new.x], &part->pixels[(uint64_t) (y - part->y) * part->stride + (new.x - part->x)],
            new.width * sizeof(uint32_t));
    }
    new.x += text.x;
    new.y += text.y;
    if (!window->is_minimized && overlaps(&new, &text)) {
        add_damage(intersect(&new, &text));
    }
    return true;
}

bool desktop_close_pixels(const struct Task* owner, uint64_t number) {
    struct Window* window = find_pixels_of(owner, number);

    if (window != NULL) {
        remove_pixels(window);
    }
    return window != NULL;
}

void desktop_close_all_pixels(const struct Task* owner) {
    for (int i = MAX_TEXT_WINDOWS; windows != NULL && i < MAX_WINDOWS; i++) {
        if (windows[i].state != WINDOW_FREE && windows[i].owner == owner) {
            remove_pixels(&windows[i]);
        }
    }
    if (grab_owner == owner) {
        grab_owner = NULL;
        pixel_buttons = 0;
    }
}

// ---- The menu ----

static void add_item(enum Action action, const char* text, const char* program) {
    items[num_items].action = action;
    items[num_items].text = text;
    copy_name(items[num_items].program, program, sizeof(items[num_items].program));
    num_items++;
}

static void add_programs() {
    struct Drive* drive = permissions_is_portable() ? drives_get(0) : permissions_installed_drive();
    struct FatEntry entry;
    uint32_t index = 0;
    int room = (canvas_height() - BAR_HEIGHT) / ITEM_HEIGHT - NUM_FIXED_ITEMS - 1;

    if (room > MAX_ITEMS - NUM_FIXED_ITEMS) {
        room = MAX_ITEMS - NUM_FIXED_ITEMS;
    }
    if (fat_find(&drive->volume, "/programs", &entry) != FAT_OK || !entry.is_folder) {
        return;
    }
    FatPlace folder = entry.cluster;
    while (room > 0 && fat_next_entry(&drive->volume, folder, &index, &entry) == FAT_OK) {
        if (!entry.is_folder) {
            add_item(ACTION_OPEN, NULL, entry.name);
            room--;
        }
    }
}

static void open_menu() {
    num_items = 0;
    add_item(ACTION_OPEN, "Command line", "");
    add_item(ACTION_OPEN, NULL, "Files");
    add_item(ACTION_OPEN, "Text editor", "edit");
    add_item(ACTION_OPEN, NULL, "Pictures");
    add_item(ACTION_OPEN, NULL, "Settings");
    add_item(ACTION_OPEN, "PC info", "pcinfo");
    add_item(ACTION_OPEN, "Task manager", "taskmanager");
    add_item(ACTION_OPEN, NULL, "Disks");
    add_programs();
    if (top_window() != NULL) {
        add_item(ACTION_FULL_SCREEN, top_window()->is_full_screen ? "Leave full screen" : "Full screen", "");
    }
    add_item(ACTION_EXIT, "Exit to the text screen", "");
    if (!permissions_is_portable()) {
        add_item(ACTION_SIGN_OUT, "Sign out", "");
    }
    add_item(ACTION_RESTART, "Restart", "");
    add_item(ACTION_SHUT_DOWN, "Shut down", "");

    is_menu_open = true;
    selected_item = -1;
    confirmed_item = -1;
    add_damage(menu_area());
    add_damage(bar_area());
    update_focus();
}

static void close_menu() {
    is_menu_open = false;
    add_damage(menu_area());
    add_damage(bar_area());
    update_focus();
}

static void select_item(int number) {
    if (number != selected_item) {
        selected_item = number;
        confirmed_item = -1;
        add_damage(menu_area());
    }
}

static void choose_item() {
    if (selected_item < 0) {
        return;
    }
    const struct Item* item = &items[selected_item];

    if (item->action == ACTION_OPEN) {
        close_menu();
        open_window(item->program, "");
        return;
    }
    if (item->action == ACTION_FULL_SCREEN) {
        close_menu();
        toggle_full_screen(top_window());
        return;
    }
    if (confirmed_item != selected_item && num_open > 0) {
        confirmed_item = selected_item;
        add_damage(menu_area());
        return;
    }
    close_menu();
    if (ask_all_to_close()) {
        show_notice("Something isn't saved yet. Answer that first.");
        return;
    }
    enum DesktopEnd end = item->action == ACTION_SIGN_OUT ? DESKTOP_SIGN_OUT : item->action == ACTION_RESTART ? DESKTOP_RESTART
        : item->action == ACTION_SHUT_DOWN ? DESKTOP_SHUT_DOWN : DESKTOP_EXIT;
    if (!ask_pixels_before_leaving(end)) {
        desktop_end(end);
    }
}

static int find_item(int x, int y) {
    for (int i = 0; i < num_items; i++) {
        struct Area area = item_area(i);

        if (is_inside(&area, x, y)) {
            return i;
        }
    }
    return -1;
}

// ---- The keyboard ----

static void handle_key(int key) {
    if (num_menus > 0) {
        tell_outside(NULL);
    }
    if (key == KEY_MENU) {
        if (is_menu_open) {
            close_menu();
        } else {
            open_menu();
            select_item(0);
        }
    } else if (key == KEY_TASK_MANAGER) {
        if (is_menu_open) {
            close_menu();
        }
        open_window("taskmanager", "");
    } else if (key == KEY_NEXT_WINDOW && !is_menu_open && num_open > 0) {
        raise(order[0]); // so that pressing it again and again shows each one
    } else if (key == KEY_CLOSE_WINDOW && !is_menu_open && top_window() != NULL) {
        ask_to_close(top_window());
    } else if (key == KEY_FULL_SCREEN && !is_menu_open && top_window() != NULL) {
        toggle_full_screen(top_window());
    } else if (key == KEY_MAXIMIZE && !is_menu_open && top_window() != NULL) {
        toggle_maximized(top_window());
    } else if (key == KEY_MINIMIZE && !is_menu_open && top_window() != NULL) {
        minimize(top_window());
    } else if (!is_menu_open) {
        return;
    } else if (key == KEY_UP) {
        select_item(selected_item <= 0 ? num_items - 1 : selected_item - 1);
    } else if (key == KEY_DOWN) {
        select_item(selected_item == num_items - 1 ? 0 : selected_item + 1);
    } else if (key == '\n') {
        choose_item();
    } else if (key == 27) {
        close_menu();
    }
}

// ---- The mouse ----

// Which edges can be held here. Near a corner, that is two of them.
static int find_edges(const struct Window* window, int x, int y) {
    int from_left = x - window->x;
    int from_top = y - window->y;
    int from_right = window->x + window->width + FRAME_WIDTH - 1 - x;
    int from_bottom = window->y + window->height + FRAME_HEIGHT - 1 - y;

    if (window->is_maximized || window->is_full_screen || !can_grow(window)
        || (from_left >= BORDER && from_top >= BORDER && from_right >= BORDER && from_bottom >= BORDER)) {
        return 0;
    }
    return (from_left < CORNER ? EDGE_LEFT : from_right < CORNER ? EDGE_RIGHT : 0)
        | (from_top < CORNER ? EDGE_TOP : from_bottom < CORNER ? EDGE_BOTTOM : 0);
}

static enum WindowPart find_part(const struct Window* window, int x, int y) {
    struct Area outside = window_area(window);
    struct Area title = title_area(window);
    struct Area minimize_button = button_area(window, PART_MINIMIZE);
    struct Area maximize_button = button_area(window, PART_MAXIMIZE);
    struct Area close_button = button_area(window, PART_CLOSE);

    return !is_inside(&outside, x, y) ? PART_NONE
        : find_edges(window, x, y) != 0 ? PART_EDGE
        : is_inside(&minimize_button, x, y) ? PART_MINIMIZE
        : is_inside(&maximize_button, x, y) ? PART_MAXIMIZE
        : is_inside(&close_button, x, y) ? PART_CLOSE
        : is_inside(&title, x, y) ? PART_TITLE : PART_TEXT;
}

static void press_title(struct Window* window) {
    uint64_t now = timer_ms();

    if (clicked_title == window && now - clicked_time < DOUBLE_CLICK_TIME) {
        toggle_maximized(window);
        return;
    }
    clicked_title = window;
    clicked_time = now;
    dragged = window;
    is_coming_loose = window->is_maximized;
    drag_x = mouse_x - window->x;
    drag_y = mouse_y - window->y;
}

static void press_bar() {
    struct Area menu_button = menu_button_area();

    if (is_inside(&menu_button, mouse_x, mouse_y)) {
        open_menu();
        return;
    }
    for (int i = 0; i < MAX_WINDOWS; i++) {
        struct Area area = task_button_area(&windows[i]);

        if (windows[i].state == WINDOW_OPEN && is_inside(&area, mouse_x, mouse_y)) {
            if (&windows[i] == top_window()) {
                minimize(&windows[i]);
            } else {
                raise(&windows[i]);
            }
            return;
        }
    }
}

static int distance(int a, int b) {
    return a > b ? a - b : b - a;
}

// ---- Text with the mouse ----

// The cell at the mouse, or the nearest one.
static int find_cell(const struct Window* window) {
    struct Area text = text_area(window);
    int column = limit((mouse_x - text.x) / FONT_WIDTH, 0, window->columns - 1);
    int row = limit((mouse_y - text.y) / FONT_HEIGHT, 0, window->rows - 1);

    return row * window->columns + column;
}

static void copy_marked() {
    const struct Window* window = marked_window;
    int start = mark_start < mark_end ? mark_start : mark_end;
    int end = (mark_start < mark_end ? mark_end : mark_start) + 1;
    char* text = memory_alloc((size_t) (end - start) * 2 + 1);
    size_t length = 0;

    if (text == NULL) {
        show_notice("There isn't enough memory to copy that.");
        return;
    }
    while (start < end) {
        int row = start / window->columns;
        int row_end = (row + 1) * window->columns;
        size_t used = length; // without the spaces at the end

        for (; start < end && start < row_end; start++) {
            uint8_t letter = window->cells[row][start % window->columns] & 0xFF;

            text[length++] = letter == '\0' ? ' ' : letter < ' ' || letter > '~' ? '?' : letter;
            used = text[length - 1] != ' ' ? length : used;
        }
        // a full row goes on in the next one
        if (used < length || start < row_end) {
            length = used;
            if (start < end) {
                text[length++] = '\n';
            }
        }
    }
    if (length > 0) {
        show_notice(clipboard_keep(CLIPBOARD_TEXT, text, length) ? "Copied. The right button pastes." : "There isn't enough memory to copy that.");
    }
    memory_free(text);
}

static void paste_text(struct Window* window) {
    size_t size;
    const uint8_t* text = clipboard_find(CLIPBOARD_TEXT, &size);

    stop_typing();
    if (text == NULL) {
        return;
    }
    typed_text = memory_alloc(size);
    if (typed_text == NULL) {
        show_notice("There isn't enough memory to paste that.");
        return;
    }
    memcpy(typed_text, text, size);
    typed_window = window;
    typed_size = size;
    typed_done = 0;
}

// Programs read what is typed in small pieces.
static void type_pasted() {
    while (typed_window != NULL && typed_window == top_window() && !is_menu_open) {
        uint8_t letter = typed_done < typed_size ? typed_text[typed_done] : 0;
        bool is_ignored = (letter < ' ' && letter != '\n' && letter != '\t') || (letter & 0xC0) == 0x80;

        if (typed_done == typed_size) {
            stop_typing();
        } else if (is_ignored || keyboard_type(letter > '~' ? '?' : letter)) {
            typed_done++;
        } else {
            return;
        }
    }
}

// The command line and most programs leave the mouse to us.
static void press_plain_text(struct Window* window, bool is_right) {
    if (window->is_game || window->console->foreground->screen_size != 0) {
        return;
    }
    if (is_right) {
        paste_text(window);
        return;
    }
    marked_window = window;
    mark_start = find_cell(window);
    mark_end = mark_start;
}

// Tell the program in a window where it was clicked.
static void press_text(struct Window* window, bool is_right) {
    if (window->owner != NULL) {
        return; // its program knows already, or this is only the edge
    }

    struct Console* console = window->console;
    struct Area text = text_area(window);
    int column = (mouse_x - text.x) / FONT_WIDTH;
    int row = (mouse_y - text.y) / FONT_HEIGHT;

    if (!console->foreground->wants_clicks) {
        press_plain_text(window, is_right);
        return;
    }
    if ((is_right && !console->foreground->wants_right_clicks)
        || !is_inside(&text, mouse_x, mouse_y) || column >= console->columns || row >= console->rows) {
        return;
    }

    uint64_t now = timer_ms();
    bool is_double = !is_right && !(console->click & (CLICK_RIGHT | CLICK_DOUBLE | CLICK_HELD | CLICK_DROP)) && now - console->click_time < DOUBLE_CLICK_TIME
        && distance(console->click & 0xFFFF, column) <= 1 && (int) (console->click >> 16 & 0xFFFF) == row;
    console->click = column | row << 16 | (is_right ? CLICK_RIGHT : 0) | (is_double ? CLICK_DOUBLE : 0);
    console->click_time = now;
    console->is_release_waiting = false;
    console->is_click_waiting = true;
    held_window = is_right ? NULL : window;
}

// The mouse moved with its button down.
static void move_held() {
    struct Console* console = held_window->console;
    struct Area text = text_area(held_window);
    bool is_outside = mouse_y < text.y || mouse_y >= text.y + text.height;
    int cell = find_cell(held_window);
    uint64_t place = cell % held_window->columns | (uint64_t) (cell / held_window->columns) << 16;

    // outside, each movement counts, so that programs can scroll
    if (console->foreground->wants_held && !console->is_click_waiting && (is_outside || (console->click & UINT32_MAX) != place)) {
        console->click = place | CLICK_HELD;
        console->is_click_waiting = true;
    }
}

// The window at the mouse, if that is over its text
static struct Window* find_text_window() {
    struct Area bar = bar_area();

    if (is_menu_open || (is_bar_visible() && is_inside(&bar, mouse_x, mouse_y))) {
        return NULL;
    }
    for (int i = num_open - 1; i >= 0; i--) {
        enum WindowPart part = order[i]->is_minimized ? PART_NONE : find_part(order[i], mouse_x, mouse_y);

        if (part != PART_NONE) {
            return part == PART_TEXT ? order[i] : NULL;
        }
    }
    return NULL;
}

static bool is_background_at_mouse() {
    struct Area bar = bar_area();

    for (int i = 0; i < num_open; i++) {
        if (!order[i]->is_minimized && find_part(order[i], mouse_x, mouse_y) != PART_NONE) {
            return false;
        }
    }
    return !is_menu_open && !is_inside(&bar, mouse_x, mouse_y);
}

#define WHEEL_ARROWS 3 // for each step
#define MOST_TURNED 30

static void turn(int steps) {
    struct Window* window = find_text_window();
    struct Console* console = window != NULL ? window->console : NULL;
    const struct Task* task = console != NULL ? console->foreground : NULL;

    if (window == NULL || window->owner != NULL || window->is_game) {
        return;
    }
    if (task->wants_wheel) {
        console->turned = limit(console->turned + steps, -MOST_TURNED, MOST_TURNED);
        return;
    }
    // other programs that use the whole window know the arrows
    bool has_screen = task->linux_program != NULL ? linux_terminal_uses_window(task) : task->screen_size != 0;
    if (window == top_window() && task->wants_all_keys && has_screen) {
        for (int i = 0; i < WHEEL_ARROWS * (steps < 0 ? -steps : steps); i++) {
            keyboard_type(steps < 0 ? KEY_UP : KEY_DOWN);
        }
    }
}

// ---- Dragging files ----

static void start_dragging_files() {
    size_t size;

    if (!is_dragging_files && (distance(mouse_x, press_x) >= DRAG_START || distance(mouse_y, press_y) >= DRAG_START)) {
        is_dragging_files = clipboard_find(CLIPBOARD_DRAGGED, &size) != NULL;
    }
}

static void drop_files() {
    struct Window* window = find_text_window();
    bool is_on_desktop = is_background_at_mouse();

    // what is dropped on the desktop is the work of the program that it comes from
    window = is_on_desktop ? held_window : window;
    if (window == NULL || window->owner != NULL || !window->console->foreground->wants_drops) {
        return;
    }
    int cell = find_cell(window);
    window->console->click = cell % window->columns | (uint64_t) (cell / window->columns) << 16 | CLICK_DROP | (is_on_desktop ? CLICK_ON_DESKTOP : 0);
    window->console->is_click_waiting = true;
    raise(window);
}

// With the right button, a click only matters to programs. False if there is no window.
static bool press_window(bool is_right) {
    for (int i = num_open - 1; i >= 0; i--) {
        struct Window* window = order[i];
        enum WindowPart part = window->is_minimized ? PART_NONE : find_part(window, mouse_x, mouse_y);

        if (part == PART_NONE) {
            continue;
        }
        raise(window);
        if (is_right && part != PART_TEXT) {
            return true;
        }
        if (part == PART_TITLE) {
            press_title(window);
        } else if (part == PART_EDGE) {
            resized = window;
            resized_edges = find_edges(window, mouse_x, mouse_y);
            old_size = window->normal;
            old_mouse_x = mouse_x;
            old_mouse_y = mouse_y;
        } else if (part == PART_TEXT) {
            press_text(window, is_right);
        } else if (part == PART_MINIMIZE || part == PART_MAXIMIZE || part == PART_CLOSE) {
            pressed_window = window;
            pressed_part = part;
            add_damage(button_area(window, part));
        }
        return true;
    }
    return false;
}

static void mark_icon(int number) {
    int old = desktop_icons_mark(number);

    if (old >= 0) {
        add_damage(desktop_icons_area(old));
    }
    if (number >= 0) {
        add_damage(desktop_icons_area(number));
    }
}

// The right button shows the folder with these files.
static void press_background(bool is_right) {
    int number = desktop_icons_find(mouse_x, mouse_y);
    uint64_t now = timer_ms();
    bool is_double = number >= 0 && number == clicked_icon && now - icon_time < DOUBLE_CLICK_TIME;

    mark_icon(number);
    clicked_icon = is_double || is_right ? -1 : number;
    icon_time = now;
    if (number >= 0 && !is_double && !is_right) {
        desktop_icons_take(number);
    }
    if (is_double || is_right) {
        char program[PATH_SIZE];
        char file[PATH_SIZE];

        desktop_icons_open(is_right ? -1 : number, program, file);
        open_window(program, file);
    }
}

static void start_press() {
    // the program decides if the mouse holds something
    clipboard_keep(CLIPBOARD_DRAGGED, NULL, 0);
    held_window = NULL;
    press_x = mouse_x;
    press_y = mouse_y;
}

static void press(bool is_right) {
    struct Area bar = bar_area();

    start_press();
    tell_outside(NULL);

    if (is_menu_open) {
        select_item(find_item(mouse_x, mouse_y));
        if (selected_item >= 0) {
            choose_item();
        } else {
            close_menu();
        }
    } else if (is_bar_visible() && is_inside(&bar, mouse_x, mouse_y)) {
        if (!is_right) {
            press_bar();
        }
    } else if (press_window(is_right)) {
        clicked_icon = -1;
        mark_icon(-1);
    } else {
        press_background(is_right);
    }
}

static void release() {
    struct Window* window = pressed_window;

    dragged = NULL;
    resized = NULL;
    if (is_dragging_files) {
        is_dragging_files = false;
        drop_files();
    } else if (held_window != NULL) {
        held_window->console->is_release_waiting = true;
    }
    held_window = NULL;
    if (marked_window != NULL) {
        if (mark_start != mark_end) {
            copy_marked();
        }
        marked_window = NULL;
    }
    if (window == NULL) {
        return;
    }

    // like everywhere, it only counts if the button is also released there
    pressed_window = NULL;
    add_damage(button_area(window, pressed_part));
    if (find_part(window, mouse_x, mouse_y) == pressed_part) {
        if (pressed_part == PART_CLOSE) {
            ask_to_close(window);
        } else if (pressed_part == PART_MAXIMIZE) {
            toggle_maximized(window);
        } else {
            minimize(window);
        }
    }
}

static void drag() {
    if (is_coming_loose) {
        if (distance(mouse_x, drag_x) < DRAG_START && distance(mouse_y, drag_y) < DRAG_START) {
            return;
        }
        // back to its normal size, with the mouse in the middle of the title
        is_coming_loose = false;
        dragged->is_maximized = false;
        drag_x = (dragged->normal.width + FRAME_WIDTH) / 2;
        dragged->normal.x = mouse_x - drag_x;
        dragged->normal.y = limit(mouse_y - drag_y, 0, canvas_height());
        place_window(dragged);
    }

    int x = limit(mouse_x - drag_x, KEEP_VISIBLE - dragged->width - FRAME_WIDTH, canvas_width() - KEEP_VISIBLE);
    int y = limit(mouse_y - drag_y, 0, canvas_height() - BAR_HEIGHT - TITLE_HEIGHT - BORDER);

    if (x != dragged->x || y != dragged->y) {
        add_damage(window_area(dragged));
        dragged->normal.x = x;
        dragged->normal.y = y;
        dragged->x = x;
        dragged->y = y;
        add_damage(window_area(dragged));
        if (dragged->owner != NULL) {
            tell(dragged, PIXELS_MOVED_WINDOW);
        }
    }
}

// One size of a window that is being resized: whole characters, and within the
// limits.
static int choose_size(int old, int change, int step, int min, int max) {
    return limit((old + change + step / 2) / step, min / step, max / step) * step;
}

static void resize() {
    struct Area size = old_size;
    int right = mouse_x - old_mouse_x;
    int down = mouse_y - old_mouse_y;
    bool has_pixels = resized->owner != NULL;
    int max_width = limit(canvas_width() - FRAME_WIDTH, 0, CONSOLE_MAX_COLUMNS * FONT_WIDTH);
    int max_height = has_pixels ? most_height() : limit(canvas_height() - BAR_HEIGHT - FRAME_HEIGHT, 0, CONSOLE_MAX_ROWS * FONT_HEIGHT);

    if (resized_edges & (EDGE_LEFT | EDGE_RIGHT)) {
        int change = resized_edges & EDGE_LEFT ? -right : right;

        size.width = has_pixels ? fit_pixels_width(resized, old_size.width + change + resized->limits.step_width / 2, most_width())
            : choose_size(old_size.width, change, FONT_WIDTH, min_width(resized), max_width);
    }
    if (resized_edges & EDGE_TOP) {
        // the title must stay on the screen
        int room = old_size.y + old_size.height;
        max_height = max_height < room ? max_height : room;
    }
    if (resized_edges & (EDGE_TOP | EDGE_BOTTOM)) {
        int change = resized_edges & EDGE_TOP ? -down : down;

        size.height = has_pixels ? fit_pixels_height(resized, old_size.height + change + resized->limits.step_height / 2, max_height)
            : choose_size(old_size.height, change, FONT_HEIGHT, min_height(resized), max_height);
    }

    // the other edge stays where it is
    if (resized_edges & EDGE_LEFT) {
        size.x = old_size.x + old_size.width - size.width;
    }
    if (resized_edges & EDGE_TOP) {
        size.y = old_size.y + old_size.height - size.height;
    }
    if (size.width != resized->width || size.height != resized->height) {
        resized->normal = size;
        place_window(resized);
    }
}

static enum PointerShape get_shape(int edges) {
    switch (edges) {
        case EDGE_LEFT:
        case EDGE_RIGHT:
            return POINTER_LEFT_RIGHT;
        case EDGE_TOP:
        case EDGE_BOTTOM:
            return POINTER_UP_DOWN;
        case EDGE_LEFT | EDGE_TOP:
        case EDGE_RIGHT | EDGE_BOTTOM:
            return POINTER_FALLING;
        case EDGE_RIGHT | EDGE_TOP:
        case EDGE_LEFT | EDGE_BOTTOM:
            return POINTER_RISING;
    }
    return POINTER_ARROW;
}

// ---- The mouse in windows with pixels ----

// The window at the mouse, if that is over its pixels
static struct Window* find_pixels() {
    for (int i = num_menus - 1; i >= 0 && !is_menu_open; i--) {
        struct Area area = window_area(menus[i]);

        if (is_inside(&area, mouse_x, mouse_y)) {
            return menus[i];
        }
    }
    struct Window* window = find_text_window();
    struct Area text = window != NULL ? text_area(window) : (struct Area) { 0 };
    return window != NULL && window->owner != NULL && is_inside(&text, mouse_x, mouse_y) ? window : NULL;
}

static void move_over(struct Window* window) {
    static int last_x;
    static int last_y;
    bool is_new = window != hovered_pixels;

    if (is_new && hovered_pixels != NULL) {
        tell(hovered_pixels, PIXELS_LEFT);
    }
    hovered_pixels = window;
    if (window != NULL && (is_new || mouse_x != last_x || mouse_y != last_y)) {
        tell(window, PIXELS_MOVED);
    }
    last_x = mouse_x;
    last_y = mouse_y;
}

static void tell_button(struct Task* owner, const struct Window* window, bool is_down, uint32_t number) {
    tell_program(owner, window, is_down ? PIXELS_BUTTON_DOWN : PIXELS_BUTTON_UP, number, keyboard_held());
}

// Everything goes to the window where the first button went down, until all are released.
static void press_pixels(struct Window* window) {
    start_press();
    clicked_icon = -1;
    mark_icon(-1);
    tell_outside(window->owner);
    if (window->state == WINDOW_OPEN) {
        raise(window);
    }
    grabbed_pixels = window;
    grab_owner = window->owner;
}

#define MOST_WHEEL 10 // steps at once

// Returns the buttons that were used for this.
static uint8_t handle_pixels_mouse(const struct MouseChange* change) {
    static const struct {
        uint8_t button;
        uint8_t number; // for programs
    } buttons[] = { { MOUSE_BUTTON_LEFT, 1 }, { MOUSE_BUTTON_MIDDLE, 2 }, { MOUSE_BUTTON_RIGHT, 3 } };
    uint8_t used = 0;

    move_over(grab_owner != NULL ? grabbed_pixels : find_pixels());
    for (int i = 0; i < 3; i++) {
        uint8_t button = buttons[i].button;
        bool is_new = change->clicked & button;
        bool is_down = change->buttons & button;

        if (pixel_buttons & button && (is_new || !is_down)) {
            pixel_buttons &= ~button;
            tell_button(grab_owner, grabbed_pixels, false, buttons[i].number);
        }
        if (!is_new) {
            continue;
        }
        if (grab_owner == NULL) {
            struct Window* window = find_pixels();

            if (window == NULL) {
                continue;
            }
            press_pixels(window);
        }
        used |= button;
        pixel_buttons |= button;
        tell_button(grab_owner, grabbed_pixels, true, buttons[i].number);
        if (!is_down) {
            pixel_buttons &= ~button; // it was very quick
            tell_button(grab_owner, grabbed_pixels, false, buttons[i].number);
        }
    }
    if (grab_owner != NULL && pixel_buttons == 0) {
        grab_owner = NULL;
        grabbed_pixels = NULL;
        move_over(find_pixels());
    }
    for (int i = 0; i < limit(change->wheel < 0 ? -change->wheel : change->wheel, 0, MOST_WHEEL) && hovered_pixels != NULL; i++) {
        tell_button(hovered_pixels->owner, hovered_pixels, true, change->wheel < 0 ? 4 : 5);
        tell_button(hovered_pixels->owner, hovered_pixels, false, change->wheel < 0 ? 4 : 5);
    }
    return used;
}

static enum PointerShape pixels_shape(const struct Window* window) {
    uint32_t shape = window->limits.pointer;

    return shape <= POINTER_RISING || shape == POINTER_TEXT ? (enum PointerShape) shape : POINTER_ARROW;
}

// Show where a window can be resized.
static enum PointerShape find_shape() {
    struct Area bar = bar_area();

    if (resized != NULL) {
        return get_shape(resized_edges);
    }
    if (is_dragging_files) {
        return POINTER_FILES;
    }
    if (dragged == NULL && (grabbed_pixels != NULL || find_pixels() != NULL)) {
        return pixels_shape(grabbed_pixels != NULL ? grabbed_pixels : find_pixels());
    }
    if (dragged != NULL || is_menu_open || (is_bar_visible() && is_inside(&bar, mouse_x, mouse_y))) {
        return POINTER_ARROW;
    }
    for (int i = num_open - 1; i >= 0; i--) {
        enum WindowPart part = order[i]->is_minimized ? PART_NONE : find_part(order[i], mouse_x, mouse_y);

        if (part != PART_NONE) {
            return part == PART_EDGE ? get_shape(find_edges(order[i], mouse_x, mouse_y)) : POINTER_ARROW;
        }
    }
    return POINTER_ARROW;
}

// True if the mouse did something.
static bool handle_mouse() {
    struct MouseChange change;

    if (!gui_take_mouse(&change)) {
        return false;
    }

    // what the desktop itself does with the mouse is none of a program's business
    bool is_used = dragged != NULL || resized != NULL || pressed_window != NULL || held_window != NULL || marked_window != NULL || is_dragging_files;
    uint8_t used = is_used ? 0 : handle_pixels_mouse(&change);
    if (dragged != NULL) {
        drag();
    }
    if (resized != NULL) {
        resize();
    }
    if (is_menu_open && !change.was_clicked && find_item(mouse_x, mouse_y) >= 0) {
        select_item(find_item(mouse_x, mouse_y));
    }
    if (change.was_clicked && !(used & MOUSE_BUTTON_LEFT)) {
        press(false);
    } else if (change.was_right_clicked && !(used & MOUSE_BUTTON_RIGHT) && dragged == NULL && resized == NULL && pressed_window == NULL) {
        press(true);
    }
    if (change.wheel != 0) {
        turn(change.wheel);
    }
    if (!change.is_down) {
        release();
    } else if (!change.was_clicked) {
        start_dragging_files();
        if (held_window != NULL && !is_dragging_files) {
            move_held();
        }
        if (marked_window != NULL) {
            mark_end = find_cell(marked_window);
        }
    }
    return true;
}

// ---- The background ----

// The program that reads the settings and the picture, or NULL
static struct Task* background_task;
static bool is_background_wanted; // start it as soon as that is possible

static struct Task* x11_task; // the same, for Linux programs that have windows
static volatile bool is_x11_wanted;

void desktop_show_background() {
    add_damage((struct Area) { 0, 0, canvas_width(), canvas_height() });
}

static struct Task* start_hidden(char* words[], int count) {
    struct ProgramPlan plan = { .count = count, .words = words };
    const char* problem;

    program_find_built_in(words[0], &plan.location);
    struct Task* task = program_start(&plan, &problem);
    if (task != NULL) {
        task->is_background = true;
    }
    return task;
}

static void start_background() {
    background_task = start_hidden((char*[]) { "settings", "apply" }, 2);
}

bool desktop_start_x11() {
    is_x11_wanted = is_running && !is_end_wanted;
    return is_x11_wanted;
}

static void collect_background() {
    if (background_task != NULL && background_task->state == TASK_ENDED) {
        tasks_free(background_task);
        background_task = NULL;
    }
    if (background_task == NULL && is_background_wanted) {
        is_background_wanted = false;
        start_background();
    }
    if (x11_task != NULL && x11_task->state == TASK_ENDED) {
        tasks_free(x11_task);
        x11_task = NULL;
    }
    if (x11_task == NULL && is_x11_wanted) {
        x11_task = start_hidden((char*[]) { "x11" }, 1);
    }
    is_x11_wanted = false; // whoever needs it asks again
}

// ---- The size of the screen ----

// Put a window on the new screen, and make it smaller if it doesn't fit any more.
static void fit_window(struct Window* window) {
    struct Area* normal = &window->normal;

    if (window->owner != NULL) {
        normal->width = fit_pixels_width(window, normal->width, most_width());
        normal->height = fit_pixels_height(window, normal->height, most_height());
        set_pixels_place(window, normal->x + BORDER, normal->y + BORDER + TITLE_HEIGHT);
        forget(window);
        place_window(window);
        return;
    }
    struct Task* task = window->console->foreground;

    if (task != NULL && task->screen_size != 0) {
        task->screen_size = UINT32_MAX; // the program gets KEY_CHANGED, even if its window fits
    }

    normal->width = limit(normal->width, 0, (canvas_width() - FRAME_WIDTH) / FONT_WIDTH * FONT_WIDTH);
    normal->height = limit(normal->height, 0, (canvas_height() - BAR_HEIGHT - FRAME_HEIGHT) / FONT_HEIGHT * FONT_HEIGHT);
    normal->x = limit(normal->x, 0, canvas_width() - normal->width - FRAME_WIDTH);
    normal->y = limit(normal->y, 0, canvas_height() - BAR_HEIGHT - normal->height - FRAME_HEIGHT);
    forget(window);
    place_window(window);
}

static void change_size(uint32_t size) {
    background_end(); // it was as big as the old screen
    gui_change_size(size);

    is_menu_open = false;
    for (int i = 0; i < num_open; i++) {
        fit_window(order[i]);
    }
    for (int i = MAX_TEXT_WINDOWS; i < MAX_WINDOWS; i++) {
        if (windows[i].state != WINDOW_FREE) {
            tell_program(windows[i].owner, NULL, PIXELS_SCREEN_CHANGED, 0, 0);
        }
    }
    num_damage = 0;
    add_damage((struct Area) { 0, 0, canvas_width(), canvas_height() });
    update_focus();
    canvas_move_pointer(mouse_x, mouse_y, POINTER_ARROW);
    is_background_wanted = true;
}

void desktop_try_size(uint32_t size) {
    size_before = size_before != 0 ? size_before : gui_size();
    wanted_size = size;
    trial_end = timer_ms() + TRIAL_TIME;
}

bool desktop_end_trial(bool is_good) {
    bool was_trial = size_before != 0;

    if (was_trial && !is_good) {
        wanted_size = size_before;
    }
    size_before = 0;
    return was_trial;
}

static void check_size() {
    if (size_before != 0 && timer_ms() >= trial_end) {
        desktop_end_trial(false);
        show_notice("The old size of the screen is back, because nobody answered.");
    }
    if (wanted_size != 0) {
        uint32_t size = wanted_size;

        wanted_size = 0;
        if (size != gui_size()) {
            change_size(size);
        }
    }
}

// ---- Starting and ending ----

static void run() {
    uint64_t text_time = 0;
    int key;

    while (!is_end_wanted) {
        uint64_t now = timer_ms();

        net_poll();
        collect_ended();
        collect_background();
        check_size();
        if (is_window_wanted) {
            open_window(wanted_program, wanted_file);
            is_window_wanted = false;
        }
        if (desktop_icons_update()) {
            clicked_icon = -1; // it may be another one now
            add_damage((struct Area) { 0, 0, canvas_width(), canvas_height() });
        }
        while ((key = keyboard_next_desktop_key()) != 0) {
            handle_key(key);
        }
        send_raw_keys();
        check_leaving();
        bool is_moved = handle_mouse();
        type_pasted();
        if (now - text_time >= TEXT_TIME) {
            text_time = now;
            update_windows(now);
        }
        draw_damage();
        if (is_moved || (is_pointer_old && gui_has_mouse())) {
            canvas_move_pointer(mouse_x, mouse_y, find_shape());
        }
        is_pointer_old = false;
        timer_rest();
    }
}

static void close_all() {
    is_background_wanted = false;
    is_x11_wanted = false;
    while (num_open > 0) {
        close_window(order[num_open - 1]);
    }
    while (num_menus > 0) {
        close_window(menus[num_menus - 1]);
    }
    draw_damage();
    if (background_task != NULL) {
        background_task->is_stop_wanted = true;
    }
    if (x11_task != NULL) {
        x11_task->is_stop_wanted = true;
    }
    clipboard_forget(); // the next person may not see it
    while (collect_ended() > 0 || background_task != NULL || x11_task != NULL) {
        collect_background();
        timer_rest();
    }
}

static void start() {
    wanted_size = 0;
    size_before = 0;
    is_background_wanted = false;
    is_window_wanted = false;
    background_start();
    is_running = true;
    is_end_wanted = false;
    is_menu_open = false;
    num_open = 0;
    num_started = 0;
    num_damage = 0;
    num_items = 0;
    held_window = NULL;
    marked_window = NULL;
    is_dragging_files = false;
    stop_typing();
    clipboard_forget();
    notice = NULL;
    dragged = NULL;
    resized = NULL;
    clicked_title = NULL;
    clicked_icon = -1;
    desktop_icons_start();
    was_hint_shown = false;
    pressed_window = NULL;
    num_menus = 0;
    leave_until = 0;
    hovered_pixels = NULL;
    grabbed_pixels = NULL;
    grab_owner = NULL;
    pixel_buttons = 0;
    keys_window = NULL;
}

static bool make_windows() {
    if (windows == NULL) {
        windows = pages_alloc(WINDOW_PAGES);
        if (windows != NULL) {
            memset(windows, 0, WINDOW_PAGES * PAGE_SIZE);
        }
    }
    if (all_cells == NULL) {
        all_cells = pages_alloc(CELL_PAGES);
    }
    return windows != NULL && all_cells != NULL;
}

const char* desktop_run(enum DesktopEnd* end) {
    if (!make_windows()) {
        return "not enough memory";
    }

    const char* problem = gui_open();

    if (problem != NULL) {
        return problem;
    }

    start();
    tasks_set_urgent(tasks_current());
    add_damage((struct Area) { 0, 0, canvas_width(), canvas_height() });
    start_background();
    open_window("", "");
    if (gui_has_mouse()) {
        canvas_move_pointer(mouse_x, mouse_y, POINTER_ARROW);
    } else {
        show_notice("No mouse was found. Ctrl+Esc opens the menu, and Ctrl+Tab changes windows.");
    }

    run();

    close_all();
    mouse_set_options(MOUSE_NORMAL_SPEED, false, false); // the next person may like something else
    keyboard_set_desktop(false, false);
    keyboard_keep_raw(false);
    tasks_set_urgent(NULL);
    is_running = false;
    // the login screen comes next, except that a size nobody has kept must not stay
    background_end();
    if (wanted_end != DESKTOP_SIGN_OUT || size_before != 0 || wanted_size != 0) {
        gui_close();
    }
    console_focus(console_main());
    *end = wanted_end;
    return NULL;
}

bool desktop_is_running() {
    return is_running;
}

void desktop_end(enum DesktopEnd end) {
    wanted_end = end;
    is_end_wanted = true;
}

void desktop_show_crash() {
    struct ConsolePicture picture;
    int left = (canvas_width() - VGA_WIDTH * FONT_WIDTH) / 2;
    int top = (canvas_height() - VGA_HEIGHT * FONT_HEIGHT) / 2;

    if (!gui_is_open()) {
        return;
    }
    console_get_picture(console_main(), &picture);
    canvas_hide_pointer();
    canvas_set_clip(0, 0, canvas_width(), canvas_height());
    canvas_fill(0, 0, canvas_width(), canvas_height(), text_colors[PRINT_COLOR_RED]);
    for (int place = 0; place < VGA_WIDTH * VGA_HEIGHT; place++) {
        struct Area area = { left + place % VGA_WIDTH * FONT_WIDTH, top + place / VGA_WIDTH * FONT_HEIGHT, FONT_WIDTH, FONT_HEIGHT };
        draw_cell(area, picture.cells[place], vga_font());
    }
    canvas_show(0, 0, canvas_width(), canvas_height());
}
