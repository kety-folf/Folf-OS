#include "dialog.h"
#include "../../lib/paint.h"

#define KEY_YES 900
#define KEY_NO 901
#define KEY_INSIDE 902
#define KEY_CHOICE 910 // and the number of the choice
#define MOST_COLUMNS 62
#define TEXT_ROWS 5
#define MENU_COLUMNS 24
#define DETAIL_COLUMNS 15 // for the names

static DrawWindow draw_window;

void dialog_start(DrawWindow draw) {
    draw_window = draw;
}

struct Box {
    int column;
    int row;
    int columns;
    int rows;
};

static void draw_frame(struct Box box) {
    int x = box.column * CELL_WIDTH;
    int y = box.row * CELL_HEIGHT;
    int width = box.columns * CELL_WIDTH;
    int height = box.rows * CELL_HEIGHT;

    paint_fill(x - 1, y - 1, width + 2, height + 2, PAINT_TEXT);
    paint_box(x, y, width, height, false);
}

// In the middle of the window, with a title. Nothing else can be clicked.
static struct Box draw_box(const char* title, int rows) {
    struct Box box = { .columns = window_columns - 4 < MOST_COLUMNS ? window_columns - 4 : MOST_COLUMNS, .rows = rows };

    box.column = (window_columns - box.columns) / 2;
    box.row = (window_rows - box.rows) / 2;
    draw_window();
    paint_forget_spots();
    draw_frame(box);
    paint_fill(box.column * CELL_WIDTH + 4, box.row * CELL_HEIGHT + 4, box.columns * CELL_WIDTH - 8, 20, PAINT_CHOSEN);
    paint_text_in(box.column * CELL_WIDTH + 12, box.row * CELL_HEIGHT + 6, (box.columns - 3) * CELL_WIDTH, title, PAINT_LIGHT);
    return box;
}

// Draw text with line breaks between words.
static void draw_text(struct Box box, const char* text) {
    int room = box.columns - 4;
    char line[MOST_COLUMNS + 1];

    for (int row = 0; row < TEXT_ROWS && *text != '\0'; row++) {
        int length = strlen(text);

        if (length > room) {
            length = room;
            while (length > 0 && text[length] != ' ') {
                length--;
            }
            length = length > 0 ? length : room; // one very long word
        }
        memcpy(line, text, length);
        line[length] = '\0';
        paint_text((box.column + 2) * CELL_WIDTH, (box.row + 2 + row) * CELL_HEIGHT, line, PAINT_TEXT);
        text += length;
        while (*text == ' ') {
            text++;
        }
    }
}

// Wait for a key. The size of the window can change meanwhile.
static int wait_for_key() {
    int key = paint_read_key();

    if (key == KEY_CHANGED && !paint_start()) {
        return KEY_ESCAPE;
    }
    return key;
}

static bool answer(const char* title, const char* text, const char* yes, const char* no) {
    while (true) {
        struct Box box = draw_box(title, TEXT_ROWS + 5);

        draw_text(box, text);
        int column = paint_button(box.column + 2, box.row + box.rows - 2, yes, KEY_YES, true) + 1;
        if (no != NULL) {
            paint_button(column, box.row + box.rows - 2, no, KEY_NO, true);
        }
        paint_show();

        int key = wait_for_key();
        if (key == '\n' || key == KEY_YES || (key == 'y' && no != NULL)) {
            return true;
        }
        if (key == KEY_ESCAPE || key == KEY_NO || key == 'n') {
            return false;
        }
    }
}

void dialog_tell(const char* title, const char* text) {
    answer(title, text, "OK", NULL);
}

void dialog_details(const char* title, const struct Details* details) {
    while (true) {
        int rows = details->count + 5 < window_rows ? details->count : window_rows - 5;
        struct Box box = draw_box(title, rows + 5);
        int x = (box.column + 2) * CELL_WIDTH;

        for (int i = 0; i < rows; i++) {
            int y = (box.row + 2 + i) * CELL_HEIGHT;

            paint_text(x, y, details->rows[i].name, PAINT_WEAK);
            paint_text_in(x + DETAIL_COLUMNS * CELL_WIDTH, y, (box.columns - 4 - DETAIL_COLUMNS) * CELL_WIDTH, details->rows[i].text, PAINT_TEXT);
        }
        paint_button(box.column + 2, box.row + box.rows - 2, "OK", KEY_YES, true);
        paint_show();

        int key = wait_for_key();
        if (key == '\n' || key == KEY_YES || key == KEY_ESCAPE) {
            return;
        }
    }
}

bool dialog_confirm(const char* title, const char* text, const char* yes) {
    return answer(title, text, yes, "Cancel");
}

bool dialog_ask(const char* title, char* text, size_t size) {
    size_t length = strlen(text);
    size_t place = length; // of the cursor

    while (true) {
        struct Box box = draw_box(title, 7);
        int room = box.columns - 5;
        size_t first = place > (size_t) room - 1 ? place - room + 1 : 0; // the letter on the left
        int x = (box.column + 2) * CELL_WIDTH;
        int y = (box.row + 2) * CELL_HEIGHT + 4;

        paint_box(x, y, (box.columns - 4) * CELL_WIDTH, 24, true);
        paint_fill(x + 1, y + 1, (box.columns - 4) * CELL_WIDTH - 2, 22, PAINT_LIGHT);
        for (int i = 0; i < room && first + i < length; i++) {
            char letter[2] = { text[first + i], '\0' };
            paint_text(x + 4 + i * CELL_WIDTH, y + 4, letter, PAINT_TEXT);
        }
        paint_fill(x + 4 + (place - first) * CELL_WIDTH, y + 3, 2, 18, PAINT_CHOSEN);
        int column = paint_button(box.column + 2, box.row + box.rows - 2, "OK", KEY_YES, true) + 1;
        paint_button(column, box.row + box.rows - 2, "Cancel", KEY_NO, true);
        paint_show();

        int key = wait_for_key();
        if (key == '\n' || key == KEY_YES) {
            return length > 0;
        }
        if (key == KEY_ESCAPE || key == KEY_NO) {
            return false;
        }
        if ((key == '\b' && place > 0) || (key == KEY_DELETE && place < length)) {
            place -= key == '\b';
            memmove(text + place, text + place + 1, length - place);
            length--;
        } else if (key == KEY_LEFT && place > 0) {
            place--;
        } else if (key == KEY_RIGHT && place < length) {
            place++;
        } else if (key == KEY_HOME) {
            place = 0;
        } else if (key == KEY_END) {
            place = length;
        } else if (key >= ' ' && key < 127 && length + 1 < size) {
            memmove(text + place + 1, text + place, length - place + 1);
            text[place++] = key;
            length++;
        }
    }
}

// ---- The menu ----

int dialog_menu(int column, int row, const struct Choice* choices, int count) {
    int selected = -1;
    struct Box box = { .column = column, .row = row, .columns = MENU_COLUMNS, .rows = count };

    while (true) {
        // where there is room for it
        box.column = box.column + box.columns >= window_columns ? window_columns - box.columns - 1 : box.column;
        box.row = box.row + box.rows >= window_rows ? window_rows - box.rows - 1 : box.row;
        draw_window();
        paint_forget_spots();
        draw_frame(box);
        paint_spot(box.column, box.row, box.columns, box.rows, KEY_INSIDE);
        for (int i = 0; i < count; i++) {
            int x = box.column * CELL_WIDTH;
            int y = (box.row + i) * CELL_HEIGHT;
            uint32_t color = !choices[i].is_enabled ? PAINT_SHADOW : i == selected ? PAINT_LIGHT : PAINT_TEXT;

            if (i == selected) {
                paint_fill(x + 3, y, MENU_COLUMNS * CELL_WIDTH - 6, CELL_HEIGHT, PAINT_CHOSEN);
            }
            paint_text(x + CELL_WIDTH, y, choices[i].text, color);
            paint_text(x + (MENU_COLUMNS - 1 - strlen(choices[i].keys)) * CELL_WIDTH, y, choices[i].keys, color);
        }
        paint_show();

        int key = paint_read_key();
        if (key == KEY_INSIDE) {
            int place = window_last_click().row - box.row;

            if (!choices[place].is_enabled) {
                continue;
            }
            return choices[place].key;
        }
        if (key == '\n' && selected >= 0) {
            return choices[selected].key;
        }
        if (key == KEY_UP || key == KEY_DOWN) {
            int step = key == KEY_UP ? -1 : 1;

            selected = selected < 0 && key == KEY_UP ? count : selected;
            for (int i = 0; i < count; i++) {
                selected = (selected + step + count) % count;
                if (choices[selected].is_enabled) {
                    break;
                }
            }
        } else if (key == KEY_CHANGED) {
            if (!paint_start()) {
                return 0;
            }
        } else if (key == PAINT_NOTHING || key == KEY_ESCAPE) {
            return 0;
        }
    }
}

// ---- Progress ----

bool work_show_progress(const struct Progress* progress) {
    int columns;
    int rows;

    // the keys aren't read meanwhile, so look at the size here
    if (screen_get_size(&columns, &rows) && (columns != window_columns || rows != window_rows)) {
        window_columns = columns;
        window_rows = rows;
        if (!paint_start()) {
            return false;
        }
    }

    struct Box box = draw_box(progress->what, 8);
    int x = (box.column + 2) * CELL_WIDTH;
    int width = (box.columns - 4) * CELL_WIDTH;
    int y = (box.row + 4) * CELL_HEIGHT;

    paint_text_in(x, (box.row + 2) * CELL_HEIGHT, width, progress->name, PAINT_TEXT);
    paint_box(x, y, width, 20, true);
    if (progress->total > 0) {
        uint64_t done = progress->done < progress->total ? progress->done : progress->total;
        paint_fill(x + 2, y + 2, (width - 4) * done / progress->total, 16, PAINT_CHOSEN);
    }
    paint_text(x, (box.row + 6) * CELL_HEIGHT, "Hold Esc to stop.", PAINT_WEAK);
    paint_show();
    return !key_is_down(KEY_ESCAPE);
}
