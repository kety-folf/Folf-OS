#include "window.h"

// The numbers of system calls are explained in src/impl/kernel/system_calls.c.

#define MAX_COLUMNS 160
#define MAX_ROWS 64
#define MAX_AREAS 128

struct Area {
    int column;
    int row;
    int columns;
    int rows;
    int key;
};

int window_columns;
int window_rows;
static uint16_t cells[MAX_COLUMNS * MAX_ROWS];
static struct Area areas[MAX_AREAS];
static int num_areas;
static struct Area picture; // no columns if there is none
static const uint32_t* picture_pixels;
static int cursor;

static uint64_t get_click() {
    return system_call(25, 0, 0, 0);
}

bool window_start() {
    get_click(); // from now on, we get these
    return screen_get_size(&window_columns, &window_rows) && window_columns <= MAX_COLUMNS && window_rows <= MAX_ROWS;
}

// ---- Drawing ----

static void put(int column, int row, char character, enum Color color, enum Color background) {
    if (column >= 0 && column < window_columns && row >= 0 && row < window_rows) {
        cells[row * window_columns + column] = (uint8_t) character | color << 8 | background << 12;
    }
}

void window_text(int column, int row, const char* text, enum Color color, enum Color background) {
    for (; *text != '\0'; text++) {
        put(column++, row, *text, color, background);
    }
}

void window_row(int row, const char* text, enum Color color, enum Color background) {
    for (int column = 0; column < window_columns; column++) {
        put(column, row, ' ', color, background);
    }
    window_text(1, row, text, color, background);
}

void window_clear(const char* title) {
    num_areas = 0;
    picture.columns = 0;
    cursor = -1;
    for (int row = 0; row < window_rows; row++) {
        window_row(row, "", WHITE, BLACK);
    }
    window_row(0, title, WHITE, BLUE);
}

bool window_area(int column, int row, int columns, int rows, int key) {
    if (num_areas == MAX_AREAS) {
        return false;
    }
    areas[num_areas++] = (struct Area) { column, row, columns, rows, key };
    return true;
}

int window_button(int column, int row, const char* text, int key, bool is_chosen) {
    int width = strlen(text) + 2;

    for (int i = 0; i < width; i++) {
        put(column + i, row, ' ', WHITE, is_chosen ? BLUE : LIGHT_GRAY);
    }
    window_text(column + 1, row, text, is_chosen ? WHITE : BLACK, is_chosen ? BLUE : LIGHT_GRAY);
    window_area(column, row, width, 1, key);
    return column + width + 1;
}

void window_pixels(int column, int row, int columns, int rows, const uint32_t* pixels) {
    if (column + columns <= window_columns && row + rows <= window_rows) {
        picture = (struct Area) { column, row, columns, rows, 0 };
        picture_pixels = pixels;
    }
}

void window_show() {
    // the picture first, so that old pixels never cover new text
    if (picture.columns == 0) {
        system_call(24, 0, 0, 0);
    }
    if (screen_show_cells(cells, window_columns, window_rows, cursor) && picture.columns != 0) {
        system_call(24, (uint64_t) picture_pixels, picture.column | picture.row << 16, picture.columns | picture.rows << 16);
    }
}

// ---- Keys ----

int window_read_key() {
    while (true) {
        int key = read_any_key();

        if (key == KEY_CHANGED) {
            screen_get_size(&window_columns, &window_rows);
        }
        if (key != KEY_CLICK) {
            return key;
        }
        uint64_t click = get_click();
        int column = click & 0xFFFF;
        int row = click >> 16 & 0xFFFF;
        // the last one is on top
        for (int i = num_areas - 1; i >= 0; i--) {
            const struct Area* area = &areas[i];

            if (column >= area->column && column < area->column + area->columns && row >= area->row && row < area->row + area->rows) {
                return area->key;
            }
        }
    }
}

bool window_ask(const char* question, char* answer, size_t size) {
    size_t length = 0;

    num_areas = 0;
    answer[0] = '\0';
    while (true) {
        window_row(window_rows - 1, question, WHITE, BLUE);
        int column = strlen(question) + 2;
        window_text(column, window_rows - 1, answer, YELLOW, BLUE);
        cursor = (window_rows - 1) * window_columns + column + length;
        window_show();

        int key = window_read_key();
        if (key == '\n') {
            return length > 0;
        }
        if (key == KEY_ESCAPE || key == KEY_CHANGED) {
            return false;
        }
        if (key == '\b' && length > 0) {
            length--;
        } else if (key >= ' ' && key < 127 && length + 1 < size) {
            answer[length++] = key;
        }
        answer[length] = '\0';
    }
}

// ---- Folders and the desktop ----

int64_t folder_next(const char* path, struct FolderItem* item) {
    return system_call(28, (uint64_t) path, (uint64_t) item, 0);
}

bool full_path(const char* path, char full[PATH_SIZE]) {
    return system_call(29, (uint64_t) path, (uint64_t) full, PATH_SIZE) == 0;
}

bool desktop_get_size(int* width, int* height) {
    int64_t size = system_call(26, 0, 0, 0);

    *width = size & 0xFFFF;
    *height = size >> 16 & 0xFFFF;
    return size > 0;
}

bool desktop_set_background(uint32_t color, const uint32_t* pixels, int width, int height) {
    return system_call(27, color, (uint64_t) pixels, width | height << 16) == 0;
}
