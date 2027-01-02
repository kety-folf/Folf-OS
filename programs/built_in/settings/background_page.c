#include "background.h"
#include "folder.h"
#include "pages.h"
#include "room.h"

#define ACROSS 6 // colors next to each other
#define NUM_COLORS 18
#define COLOR_COLUMNS 3 // the size of one
#define COLOR_ROWS 2
#define BOX_COLUMN 1
#define PREVIEW_COLUMNS 16
#define BOX_COLUMNS (ACROSS * COLOR_COLUMNS + 2 + PREVIEW_COLUMNS) // colors, space, preview
#define BOX_ROWS 6
#define BOX_WIDTH (BOX_COLUMNS * CELL_WIDTH)
#define BOX_HEIGHT (BOX_ROWS * CELL_HEIGHT)
#define PREVIEW_WIDTH (PREVIEW_COLUMNS * CELL_WIDTH)

// What a click gives
#define KEY_FIRST_COLOR 1000
#define KEY_FIRST_SIZE 1100

static const uint32_t colors[NUM_COLORS] = {
    0x1F6F78, 0x1E3A5F, 0x3B6EA5, 0x6CA6CD, 0x4B3F72, 0x8E6BBF,
    0x2E5E3E, 0x5B8C5A, 0xA3B18A, 0x8A3B12, 0xC8643C, 0xE0A458,
    0x6B1E2E, 0xC06080, 0xF0E4D0, 0x000000, 0x404448, 0xA0A4A8,
};

static struct Background background;
static struct Picture picture;
static bool has_picture;
static size_t picture_end; // room that is used for it
static uint32_t* pixels; // the whole desktop
static int width;
static int height;
static const char* message;
static bool is_picture_problem; // the message says why a picture can't be used
static uint32_t box[BOX_WIDTH * BOX_HEIGHT];

static int find_color() {
    for (int i = 0; i < NUM_COLORS; i++) {
        if (colors[i] == background.color) {
            return i;
        }
    }
    return -1;
}

static void fill(int x, int y, int fill_width, int fill_height, uint32_t color) {
    for (int row = y; row < y + fill_height; row++) {
        for (int column = x; column < x + fill_width; column++) {
            box[row * BOX_WIDTH + column] = color;
        }
    }
}

static void draw_box() {
    int chosen = find_color();

    fill(0, 0, BOX_WIDTH, BOX_HEIGHT, 0);
    for (int i = 0; i < NUM_COLORS; i++) {
        int x = i % ACROSS * COLOR_COLUMNS * CELL_WIDTH;
        int y = i / ACROSS * COLOR_ROWS * CELL_HEIGHT;

        fill(x, y, 22, 30, i == chosen ? 0xFFFFFF : 0x606060);
        fill(x + 1, y + 1, 20, 28, i == chosen ? 0 : colors[i]);
        fill(x + 3, y + 3, 16, 24, colors[i]);
    }
    if (pixels != NULL) {
        // the desktop, but small
        struct Picture desktop = { .first = pixels, .step_x = 1, .step_y = width, .width = width, .height = height };
        int small_width = PREVIEW_WIDTH;
        int small_height = height * PREVIEW_WIDTH / width;

        if (small_height > BOX_HEIGHT) {
            small_height = BOX_HEIGHT;
            small_width = width * BOX_HEIGHT / height;
        }
        picture_scale(&desktop, 0, 0, width, height, box + BOX_WIDTH - PREVIEW_WIDTH, BOX_WIDTH, small_width, small_height);
    }
}

static void draw() {
    static const char* const size_texts[NUM_SIZES] = { "Fill", "Fit", "Center" };
    const char* name = background.picture[0] == '\0' ? "none" : path_name(background.picture);

    window_clear("Settings - background");
    window_text(BOX_COLUMN, 1, "Colors", LIGHT_GRAY, BLACK);
    window_text(BOX_COLUMN + BOX_COLUMNS - PREVIEW_COLUMNS, 1, "Now", LIGHT_GRAY, BLACK);
    draw_box();
    window_pixels(BOX_COLUMN, 2, BOX_COLUMNS, BOX_ROWS, box);
    for (int i = 0; i < NUM_COLORS; i++) {
        window_area(BOX_COLUMN + i % ACROSS * COLOR_COLUMNS, 2 + i / ACROSS * COLOR_ROWS, COLOR_COLUMNS, COLOR_ROWS, KEY_FIRST_COLOR + i);
    }

    window_text(1, 8, "Picture:", LIGHT_GRAY, BLACK);
    window_text(10, 8, name, WHITE, BLACK);
    int column = window_button(1, 9, "Picture...", 'p', false);
    column = window_button(column, 9, "Other color...", 'c', false);
    window_button(column, 9, "Back", KEY_ESCAPE, false);
    if (has_picture) {
        column = 1;
        for (int i = 0; i < NUM_SIZES; i++) {
            column = window_button(column, 10, size_texts[i], KEY_FIRST_SIZE + i, background.size == (enum PictureSize) i);
        }
    }
    if (message == NULL) {
        window_row(window_rows - 1, "Arrows, P, C and S work too. Esc goes back.", LIGHT_GRAY, BLACK);
    } else if (is_picture_problem) {
        window_row(window_rows - 1, "No picture:", YELLOW, BLACK);
        window_text(13, window_rows - 1, message, YELLOW, BLACK);
    } else {
        window_row(window_rows - 1, message, YELLOW, BLACK);
    }
    window_show();
}

// Show the background on the desktop.
static void show_background() {
    room_reset(picture_end);
    pixels = background_draw(&background, has_picture ? &picture : NULL, width, height);
    if (pixels == NULL || !desktop_set_background(background.color, has_picture ? pixels : NULL, width, height)) {
        message = "There is not enough memory for this.";
    }
}

static void read_picture() {
    room_reset(0);
    picture_end = 0;
    has_picture = false;
    if (background.picture[0] != '\0') {
        const char* problem = background_read_picture(&background, &picture);

        has_picture = problem == NULL;
        message = problem;
        is_picture_problem = problem != NULL;
        picture_end = has_picture ? room_used() : 0;
    }
}

static void change() {
    message = NULL;
    show_background();
    if (!background_save(&background)) {
        message = "Couldn't save this for next time.";
    }
}

static void choose_color(uint32_t color) {
    background.color = color;
    background.picture[0] = '\0';
    read_picture();
    change();
}

static void choose_picture() {
    struct Background old = background;

    message = NULL;
    if (background.picture[0] == '\0' && !full_path(NULL, background.picture)) {
        return;
    }
    if (!folder_choose("Choose a picture", background.picture)) {
        background = old;
        return;
    }
    window_clear("Settings");
    window_text(1, 2, "Reading the picture...", WHITE, BLACK);
    window_show();
    read_picture();
    if (has_picture) {
        change();
        return;
    }
    const char* problem = message;
    background = old;
    read_picture();
    show_background();
    message = problem;
    is_picture_problem = true;
}

static void ask_color() {
    char text[8];
    uint32_t color;

    message = NULL;
    if (window_ask("Color, like 3B6EA5:", text, sizeof(text))) {
        if (read_color(text, &color)) {
            choose_color(color);
        } else {
            message = "That needs 6 digits, from 0 to F.";
        }
    }
}

// The screen may have another size now.
static void check_screen() {
    int old_width = width;
    int old_height = height;

    if (desktop_get_size(&width, &height) && (width != old_width || height != old_height)) {
        room_reset(picture_end);
        pixels = background_draw(&background, has_picture ? &picture : NULL, width, height);
    }
}

// ---- Keys ----

static void handle_key(int key) {
    int color = find_color();

    is_picture_problem = is_picture_problem && message != NULL && key == KEY_CHANGED;
    if (key >= KEY_FIRST_COLOR && key < KEY_FIRST_COLOR + NUM_COLORS) {
        choose_color(colors[key - KEY_FIRST_COLOR]);
    } else if (key >= KEY_FIRST_SIZE && key < KEY_FIRST_SIZE + NUM_SIZES) {
        background.size = key - KEY_FIRST_SIZE;
        change();
    } else if (key == 's' && has_picture) {
        background.size = (background.size + 1) % NUM_SIZES;
        change();
    } else if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) {
        int step = key == KEY_LEFT ? NUM_COLORS - 1 : key == KEY_RIGHT ? 1 : key == KEY_UP ? NUM_COLORS - ACROSS : ACROSS;
        choose_color(colors[color < 0 ? 0 : (color + step) % NUM_COLORS]);
    } else if (key == 'p') {
        choose_picture();
    } else if (key == 'c') {
        ask_color();
    }
}

void background_show() {
    int key = 0;

    message = NULL;
    is_picture_problem = false;
    desktop_get_size(&width, &height);
    background_load(&background);
    read_picture();
    room_reset(picture_end);
    pixels = background_draw(&background, has_picture ? &picture : NULL, width, height);
    while (key != 'q' && key != KEY_ESCAPE) {
        draw();
        key = window_read_key();
        check_screen();
        handle_key(key);
    }
    room_reset(0);
}
