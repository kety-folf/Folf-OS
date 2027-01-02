#include "ask.h"

#define KEY_FIRST_FIELD 1000
#define KEY_SAVE 1100
#define FIRST_ROW 4
#define TEXT_COLUMN 22

bool settings_ask(const char* page, const char* title, const char* question, const char* wrong, char* answer, size_t size, bool is_secret) {
    size_t length = 0;

    memset(answer, 0, size);
    while (true) {
        int room = window_columns - 4;
        int first = (int) length > room ? (int) length - room : 0; // show the end of a long one

        window_clear(page);
        window_text(1, 2, title, WHITE, BLACK);
        window_text(1, 4, question, LIGHT_GRAY, BLACK);
        for (int i = 0; i <= room; i++) {
            char letter[2] = " ";

            if (first + i < (int) length) {
                letter[0] = is_secret ? '*' : answer[first + i];
            } else if (first + i == (int) length) {
                letter[0] = '_';
            }
            window_text(1 + i, 5, letter, WHITE, BLUE);
        }
        if (wrong != NULL) {
            window_text(1, 7, wrong, YELLOW, BLACK);
        }
        window_button(window_button(1, 9, "OK", '\n', true), 9, "Cancel", KEY_ESCAPE, false);
        window_show();

        int key = window_read_key();
        if (key == '\n' && length > 0) {
            return true;
        }
        if (key == KEY_ESCAPE) {
            memset(answer, 0, size);
            return false;
        }
        if (key == '\b' && length > 0) {
            answer[--length] = '\0';
        } else if (key >= ' ' && key < 127 && length + 1 < size) {
            answer[length++] = key;
        }
    }
}

static void draw_fields(const char* page, const char* title, const struct Field* fields, int count, int chosen, const char* wrong) {
    window_clear(page);
    window_text(1, 2, title, WHITE, BLACK);
    for (int i = 0; i < count; i++) {
        enum Color background = i == chosen ? BLUE : DARK_GRAY;
        // show the end of a long one
        int room = window_columns - TEXT_COLUMN - 2;
        int width = (int) fields[i].size < room ? (int) fields[i].size : room;
        int length = strlen(fields[i].text);
        int first = length > width ? length - width : 0;

        window_text(1, FIRST_ROW + i, fields[i].name, i == chosen ? WHITE : LIGHT_GRAY, BLACK);
        for (int j = 0; j <= width; j++) {
            window_text(TEXT_COLUMN + j, FIRST_ROW + i, " ", WHITE, background);
        }
        window_text(TEXT_COLUMN, FIRST_ROW + i, fields[i].text + first, WHITE, background);
        if (i == chosen) {
            window_text(TEXT_COLUMN + length - first, FIRST_ROW + i, "_", WHITE, background);
        }
        window_area(1, FIRST_ROW + i, TEXT_COLUMN + width, 1, KEY_FIRST_FIELD + i);
    }
    if (wrong != NULL) {
        window_text(1, FIRST_ROW + count + 1, wrong, YELLOW, BLACK);
    }
    window_button(window_button(1, FIRST_ROW + count + 3, "Save", KEY_SAVE, false), FIRST_ROW + count + 3, "Cancel", KEY_ESCAPE, false);
    window_row(window_rows - 1, "Arrows or Enter for the next one. Enter on the last one saves.", LIGHT_GRAY, BLACK);
    window_show();
}

bool settings_ask_fields(const char* page, const char* title, struct Field* fields, int count, int* chosen, const char* wrong) {
    while (true) {
        draw_fields(page, title, fields, count, *chosen, wrong);

        int key = window_read_key();
        char* text = fields[*chosen].text;
        size_t length = strlen(text);

        if (key == KEY_SAVE || (key == '\n' && *chosen == count - 1)) {
            return true;
        }
        if (key == KEY_ESCAPE) {
            return false;
        }
        if (key >= KEY_FIRST_FIELD && key < KEY_FIRST_FIELD + count) {
            *chosen = key - KEY_FIRST_FIELD;
        } else if (key == KEY_UP && *chosen > 0) {
            --*chosen;
        } else if ((key == KEY_DOWN || key == '\n' || key == '\t') && *chosen < count - 1) {
            ++*chosen;
        } else if (key == '\b' && length > 0) {
            text[length - 1] = '\0';
        } else if (key > ' ' && key < 127 && length + 1 < fields[*chosen].size) {
            text[length] = key;
            text[length + 1] = '\0';
        }
    }
}
