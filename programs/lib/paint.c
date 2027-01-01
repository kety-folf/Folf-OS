#include "paint.h"
#include "room.h"

#define MAX_SPOTS 512
#define KEY_ANYWHERE 999 // the whole window is one area, because there can't be many

extern const uint8_t built_in_font[256][16]; // the same as in the kernel

struct Spot {
    int column;
    int row;
    int columns;
    int rows;
    int key;
};

int paint_width;
int paint_height;
static uint32_t* pixels;
static struct Spot spots[MAX_SPOTS];
static int num_spots;

bool paint_start() {
    room_reset(0);
    paint_width = window_columns * CELL_WIDTH;
    paint_height = window_rows * CELL_HEIGHT;
    pixels = room_take((size_t) paint_width * paint_height * sizeof(uint32_t));
    return pixels != NULL;
}

// ---- Drawing ----

void paint_fill(int x, int y, int width, int height, uint32_t color) {
    int left = x > 0 ? x : 0;
    int top = y > 0 ? y : 0;
    int right = x + width < paint_width ? x + width : paint_width;
    int bottom = y + height < paint_height ? y + height : paint_height;

    for (int row = top; row < bottom; row++) {
        for (int column = left; column < right; column++) {
            pixels[row * paint_width + column] = color;
        }
    }
}

void paint_box(int x, int y, int width, int height, bool is_pressed) {
    uint32_t first = is_pressed ? PAINT_SHADOW : PAINT_LIGHT;
    uint32_t second = is_pressed ? PAINT_LIGHT : PAINT_SHADOW;

    paint_fill(x, y, width, height, PAINT_FACE);
    paint_fill(x, y, width, 1, first);
    paint_fill(x, y, 1, height, first);
    paint_fill(x, y + height - 1, width, 1, second);
    paint_fill(x + width - 1, y, 1, height, second);
}

static void paint_letter(int x, int y, uint8_t letter, uint32_t color) {
    for (int row = 0; row < CELL_HEIGHT; row++) {
        uint8_t bits = built_in_font[letter][row];

        for (int column = 0; bits != 0; column++, bits <<= 1) {
            if (bits & 0x80) {
                paint_fill(x + column, y + row, 1, 1, color);
            }
        }
    }
}

void paint_text(int x, int y, const char* text, uint32_t color) {
    for (; *text != '\0'; text++, x += CELL_WIDTH) {
        paint_letter(x, y, *text, color);
    }
}

void paint_text_in(int x, int y, int width, const char* text, uint32_t color) {
    int room = width / CELL_WIDTH;
    int length = strlen(text);

    if (length <= room) {
        paint_text(x, y, text, color);
        return;
    }
    for (int i = 0; i < room; i++) {
        paint_letter(x + i * CELL_WIDTH, y, i < room - 2 ? text[i] : '.', color);
    }
}

void paint_icon(int x, int y, const char* const rows[16], const uint32_t* colors, int scale) {
    for (int row = 0; row < 16; row++) {
        for (int column = 0; rows[row][column] != '\0'; column++) {
            if (rows[row][column] != ' ') {
                paint_fill(x + column * scale, y + row * scale, scale, scale, colors[rows[row][column] - 'a']);
            }
        }
    }
}

// ---- Things to click on ----

void paint_forget_spots() {
    num_spots = 0;
}

void paint_spot(int column, int row, int columns, int rows, int key) {
    if (num_spots < MAX_SPOTS) {
        spots[num_spots++] = (struct Spot) { column, row, columns, rows, key };
    }
}

int paint_button(int column, int row, const char* text, int key, bool is_enabled) {
    int columns = strlen(text) + 2;
    int x = column * CELL_WIDTH;
    int y = row * CELL_HEIGHT + 4;

    paint_box(x, y, columns * CELL_WIDTH, 24, false);
    if (!is_enabled) {
        paint_text(x + CELL_WIDTH + 1, y + 5, text, PAINT_LIGHT);
    }
    paint_text(x + CELL_WIDTH, y + 4, text, is_enabled ? PAINT_TEXT : PAINT_SHADOW);
    if (is_enabled) {
        paint_spot(column, row, columns, 2, key);
    }
    return column + columns;
}

void paint_show() {
    window_clear("");
    window_area(0, 0, window_columns, window_rows, KEY_ANYWHERE);
    window_pixels(0, 0, window_columns, window_rows, pixels);
    window_show();
}

static int find_spot() {
    uint64_t click = system_call(25, 0, 0, 0);
    int column = click & 0xFFFF;
    int row = click >> 16 & 0xFFFF;
    for (int i = num_spots - 1; i >= 0; i--) {
        const struct Spot* spot = &spots[i];

        if (column >= spot->column && column < spot->column + spot->columns && row >= spot->row && row < spot->row + spot->rows) {
            return spot->key;
        }
    }
    return PAINT_NOTHING;
}

int paint_read_key() {
    int key = window_read_key();

    return key == KEY_ANYWHERE ? find_spot() : key;
}

int paint_read_key_within(uint32_t ms) {
    int key = system_call(58, ms, 0, 0);

    if (key == KEY_CHANGED) {
        screen_get_size(&window_columns, &window_rows);
    }
    return key == KEY_CLICK ? find_spot() : key;
}
