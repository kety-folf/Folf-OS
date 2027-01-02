#include "dialog.h"
#include "clipboard.h"

#define KEY_CANCEL 900
#define KEY_CHOICE 910 // and the number of the choice
#define MOST_COLUMNS 62
#define TEXT_ROWS 5
#define KEY_PASTE 22 // Ctrl+V, if the program asks for such keys

static DrawWindow draw_window;

void dialog_start(DrawWindow draw) {
    draw_window = draw;
}

void dialog_draw_window() {
    draw_window();
}

void dialog_draw_frame(struct Box box) {
    int x = box.column * CELL_WIDTH;
    int y = box.row * CELL_HEIGHT;
    int width = box.columns * CELL_WIDTH;
    int height = box.rows * CELL_HEIGHT;

    paint_fill(x - 1, y - 1, width + 2, height + 2, PAINT_TEXT);
    paint_box(x, y, width, height, false);
}

struct Box dialog_draw_box(const char* title, int rows) {
    struct Box box = { .columns = window_columns - 4 < MOST_COLUMNS ? window_columns - 4 : MOST_COLUMNS, .rows = rows };

    box.column = (window_columns - box.columns) / 2;
    box.row = (window_rows - box.rows) / 2;
    draw_window();
    paint_forget_spots();
    dialog_draw_frame(box);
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

int dialog_read_key() {
    int key = paint_read_key();

    if (key == KEY_CHANGED && !paint_start()) {
        return KEY_ESCAPE;
    }
    return key;
}

// Show a text with buttons. Returns the number of the button, or -1 for Cancel and Esc.
static int answer(const char* title, const char* text, const char* const* buttons, int count, bool has_cancel) {
    int selected = 0; // what Enter does

    while (true) {
        struct Box box = dialog_draw_box(title, TEXT_ROWS + 5);
        int row = box.row + box.rows - 2;
        int column = box.column + 2;

        draw_text(box, text);
        for (int i = 0; i < count; i++) {
            int end = paint_button(column, row, buttons[i], KEY_CHOICE + i, true);

            if (count > 1 && i == selected) {
                paint_fill((column + 1) * CELL_WIDTH, (row + 1) * CELL_HEIGHT + 6, (end - column - 2) * CELL_WIDTH, 2, PAINT_CHOSEN);
            }
            column = end + 1;
        }
        if (has_cancel) {
            paint_button(column, row, "Cancel", KEY_CANCEL, true);
        }
        paint_show();

        int key = dialog_read_key();
        if (key == '\n' || (key == 'y' && has_cancel && count == 1)) {
            return selected;
        }
        if (key == KEY_LEFT || key == KEY_RIGHT || key == '\t') {
            selected = (selected + (key == KEY_LEFT ? count - 1 : 1)) % count;
        }
        if (key >= KEY_CHOICE && key < KEY_CHOICE + count) {
            return key - KEY_CHOICE;
        }
        if (key == KEY_ESCAPE || key == KEY_CANCEL || key == 'n') {
            return -1;
        }
    }
}

void dialog_tell(const char* title, const char* text) {
    static const char* const ok = "OK";

    answer(title, text, &ok, 1, false);
}

bool dialog_confirm(const char* title, const char* text, const char* yes) {
    return answer(title, text, &yes, 1, true) == 0;
}

int dialog_choose(const char* title, const char* text, const char* const* buttons, int count) {
    return answer(title, text, buttons, count, true);
}

bool dialog_ask(const char* title, char* text, size_t size) {
    return dialog_ask_about(title, "", text, size);
}

// Put the first line of what was copied at the cursor. Returns how much that is.
static size_t paste(char* text, size_t length, size_t place, size_t size) {
    char copied[256];
    int64_t count = clipboard_get(CLIPBOARD_TEXT, copied, sizeof(copied));
    size_t used = 0;

    count = count > (int64_t) sizeof(copied) ? (int64_t) sizeof(copied) : count;
    while ((int64_t) used < count && copied[used] >= ' ' && copied[used] < 127 && length + used + 1 < size) {
        used++;
    }
    memmove(text + place + used, text + place, length - place + 1);
    memcpy(text + place, copied, used);
    return used;
}

bool dialog_ask_about(const char* title, const char* question, char* text, size_t size) {
    int question_rows = question[0] != '\0' ? 3 : 0;
    size_t length = strlen(text);
    size_t place = length; // of the cursor

    while (true) {
        struct Box box = dialog_draw_box(title, 7 + question_rows);
        int room = box.columns - 5;
        size_t first = place > (size_t) room - 1 ? place - room + 1 : 0; // the letter on the left
        int x = (box.column + 2) * CELL_WIDTH;
        int y = (box.row + 2 + question_rows) * CELL_HEIGHT + 4;

        draw_text(box, question);
        paint_box(x, y, (box.columns - 4) * CELL_WIDTH, 24, true);
        paint_fill(x + 1, y + 1, (box.columns - 4) * CELL_WIDTH - 2, 22, PAINT_LIGHT);
        for (int i = 0; i < room && first + i < length; i++) {
            char letter[2] = { text[first + i], '\0' };
            paint_text(x + 4 + i * CELL_WIDTH, y + 4, letter, PAINT_TEXT);
        }
        paint_fill(x + 4 + (place - first) * CELL_WIDTH, y + 3, 2, 18, PAINT_CHOSEN);
        int column = paint_button(box.column + 2, box.row + box.rows - 2, "OK", KEY_CHOICE, true) + 1;
        paint_button(column, box.row + box.rows - 2, "Cancel", KEY_CANCEL, true);
        paint_show();

        int key = dialog_read_key();
        if (key == '\n' || key == KEY_CHOICE) {
            return length > 0;
        }
        if (key == KEY_ESCAPE || key == KEY_CANCEL) {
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
        } else if (key == KEY_PASTE) {
            size_t used = paste(text, length, place, size);

            place += used;
            length += used;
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
