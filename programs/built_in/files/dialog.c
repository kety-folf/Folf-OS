#include "dialog.h"

#define KEY_OK 900
#define KEY_INSIDE 902
#define MENU_COLUMNS 24
#define DETAIL_COLUMNS 15 // for the names

void dialog_details(const char* title, const struct Details* details) {
    while (true) {
        int rows = details->count + 5 < window_rows ? details->count : window_rows - 5;
        struct Box box = dialog_draw_box(title, rows + 5);
        int x = (box.column + 2) * CELL_WIDTH;

        for (int i = 0; i < rows; i++) {
            int y = (box.row + 2 + i) * CELL_HEIGHT;

            paint_text(x, y, details->rows[i].name, PAINT_WEAK);
            paint_text_in(x + DETAIL_COLUMNS * CELL_WIDTH, y, (box.columns - 4 - DETAIL_COLUMNS) * CELL_WIDTH, details->rows[i].text, PAINT_TEXT);
        }
        paint_button(box.column + 2, box.row + box.rows - 2, "OK", KEY_OK, true);
        paint_show();

        int key = dialog_read_key();
        if (key == '\n' || key == KEY_OK || key == KEY_ESCAPE) {
            return;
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
        dialog_draw_window();
        paint_forget_spots();
        dialog_draw_frame(box);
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

    struct Box box = dialog_draw_box(progress->what, 8);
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
