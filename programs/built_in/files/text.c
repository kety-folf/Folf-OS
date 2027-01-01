#include "text.h"
#include "dialog.h"
#include "../../lib/folder.h"
#include "../../lib/paint.h"
#include "../../lib/room.h"

#define MOST_LINES 200000
#define TAB 4
#define TOP_ROWS 2 // with the buttons

#define KEY_CLOSE 800

static uint32_t* lines; // where each one starts
static int num_lines;
static const uint8_t* text;
static size_t text_size;
static int top; // the first line that is shown

static int get_rows() {
    return window_rows - TOP_ROWS;
}

// Go over one line of the window, and draw it if y isn't negative. Returns where the next
// one starts.
static size_t use_line(size_t place, int y) {
    int room = window_columns - 2;
    int column = 0;

    while (place < text_size) {
        uint8_t letter = text[place];
        int columns = letter == '\t' ? TAB - column % TAB : letter == '\r' || (letter & 0xC0) == 0x80 ? 0 : 1;

        if (letter == '\n') {
            return place + 1;
        }
        if (column + columns > room) {
            return place;
        }
        if (y >= 0 && columns > 0 && letter > ' ') {
            // letters outside ASCII have several bytes, and the font doesn't have them
            char shown[2] = { letter < 127 ? letter : '?', '\0' };
            paint_text((1 + column) * CELL_WIDTH, y, shown, PAINT_TEXT);
        }
        column += columns;
        place++;
    }
    return place;
}

static const char* load(const char* path) {
    uint8_t* data;

    if (!paint_start()) {
        return "There isn't enough memory.";
    }
    const char* problem = room_read_file(path, &data, &text_size);
    lines = problem == NULL ? room_take(MOST_LINES * sizeof(uint32_t)) : NULL;
    if (lines == NULL) {
        return problem != NULL ? problem : "There isn't enough memory.";
    }
    text = data;
    num_lines = 0;
    for (size_t place = 0; place < text_size && num_lines < MOST_LINES;) {
        lines[num_lines++] = place;
        place = use_line(place, -1);
    }
    return NULL;
}

static void draw(const char* path) {
    paint_forget_spots();
    paint_fill(0, 0, paint_width, TOP_ROWS * CELL_HEIGHT, PAINT_FACE);
    paint_fill(0, TOP_ROWS * CELL_HEIGHT, paint_width, paint_height, PAINT_LIGHT);
    int column = paint_button(0, 0, "Close", KEY_CLOSE, true);
    column = paint_button(column, 0, "Up", KEY_PAGE_UP, top > 0);
    column = paint_button(column, 0, "Down", KEY_PAGE_DOWN, top + get_rows() < num_lines);
    paint_text_in((column + 1) * CELL_WIDTH, 8, paint_width - (column + 2) * CELL_WIDTH, path_name(path), PAINT_TEXT);
    for (int row = 0; row < get_rows() && top + row < num_lines; row++) {
        use_line(lines[top + row], (TOP_ROWS + row) * CELL_HEIGHT);
    }
    paint_show();
}

void text_show(const char* path) {
    const char* problem = load(path);

    top = 0;
    while (problem == NULL) {
        int last = num_lines > get_rows() ? num_lines - get_rows() : 0;

        top = top > last ? last : top < 0 ? 0 : top;
        draw(path);
        switch (paint_read_key()) {
            case KEY_ESCAPE: case KEY_CLOSE: case 'q': case '\b': return;
            case KEY_UP: top--; break;
            case KEY_DOWN: case '\n': top++; break;
            case KEY_PAGE_UP: top -= get_rows() - 1; break;
            case KEY_PAGE_DOWN: case ' ': top += get_rows() - 1; break;
            case KEY_HOME: top = 0; break;
            case KEY_END: top = last; break;
            case KEY_CHANGED: problem = load(path); break;
        }
    }
    if (paint_start()) {
        dialog_tell(path_name(path), problem);
    }
}
