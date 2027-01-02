#include "pages.h"
#include "screen.h"
#include "window.h"
#include "words.h"

#define KEY_FIRST_SCREEN 1000

#define SIZE_TEXT 12 // "3840 x 2160"
#define SIZE_COLUMNS 15 // of its button, and the space after it

static int width; // now
static int height;

static void write_size(char text[SIZE_TEXT], struct ScreenSize size) {
    text[0] = '\0';
    add_number(text, SIZE_TEXT, size.width);
    add_text(text, SIZE_TEXT, " x ");
    add_number(text, SIZE_TEXT, size.height);
}

static int count_across() {
    return (window_columns - 1) / SIZE_COLUMNS;
}

// Chosen is for the arrow keys.
static void draw_screen(const struct ScreenSize* sizes, int count, int chosen, const char* result) {
    int last_row = 2 + (count - 1) / count_across();

    window_clear("Settings - screen size");
    for (int i = 0; i < count; i++) {
        char name[SIZE_TEXT];
        size_t length;

        write_size(name, sizes[i]);
        for (length = strlen(name); length < SIZE_TEXT - 1; length++) {
            name[length] = ' '; // all buttons are as wide
        }
        name[length] = '\0';
        window_button(1 + i % count_across() * SIZE_COLUMNS, 2 + i / count_across(), name, KEY_FIRST_SCREEN + i, i == chosen);
    }
    window_button(1, last_row + 2, "Back", KEY_ESCAPE, false);
    window_row(window_rows - 1, result != NULL ? result : "Click a size, or use the arrows and Enter. Esc goes back.", result != NULL ? YELLOW : LIGHT_GRAY, BLACK);
    window_show();
}

// Ask if the new size is good. It may not be visible at all, so without an answer
// Folf-OS goes back to the old one by itself.
static const char* ask_keep(struct ScreenSize size) {
    char name[SIZE_TEXT];

    write_size(name, size);
    while (true) {
        window_clear("Settings - screen size");
        window_text(1, 2, "This is", LIGHT_GRAY, BLACK);
        window_text(9, 2, name, WHITE, BLACK);
        window_text(1, 3, "Without an answer, the old size comes back after 20 seconds.", LIGHT_GRAY, BLACK);
        window_button(window_button(1, 5, "Keep it", 'k', true), 5, "Go back", KEY_ESCAPE, false);
        window_row(window_rows - 1, "K or Enter keeps it, and Esc goes back.", LIGHT_GRAY, BLACK);
        window_show();

        int key = window_read_key();
        if (key == KEY_CHANGED) {
            int old_width = width;
            int old_height = height;

            desktop_get_size(&width, &height);
            if ((old_width != width || old_height != height) && (width != size.width || height != size.height)) {
                return "The old size is back.";
            }
        } else if (key == 'k' || key == '\n') {
            int64_t result = screen_keep(size);
            return result >= 0 ? "Saved for everyone on this computer." : "That couldn't be saved.";
        } else if (key == KEY_ESCAPE) {
            screen_go_back();
            return "The old size is back.";
        }
    }
}

static const char* change_screen(struct ScreenSize size) {
    int64_t result = screen_try(size);

    if (result == 0) {
        return ask_keep(size);
    }
    if (result == 1) {
        result = screen_keep(size);
    }
    if (result == 1) {
        return "Saved. Restart the computer to use this size.";
    }
    return result == SCREEN_NOT_ALLOWED ? "Only an admin can change the size of the screen."
        : "This computer can only change it if Folf-OS is installed.";
}

void screen_show() {
    struct ScreenSize sizes[SCREEN_MOST_SIZES];
    int count = screen_get_sizes(sizes);
    const char* result = NULL;
    int chosen = 0;

    desktop_get_size(&width, &height);
    if (count <= 0) {
        return;
    }
    for (int i = 0; i < count; i++) {
        chosen = sizes[i].width == width && sizes[i].height == height ? i : chosen;
    }
    while (true) {
        draw_screen(sizes, count, chosen, result);
        int key = window_read_key();
        int step = key == KEY_LEFT ? -1 : key == KEY_RIGHT ? 1 : key == KEY_UP ? -count_across() : key == KEY_DOWN ? count_across() : 0;

        desktop_get_size(&width, &height);
        if (chosen + step >= 0 && chosen + step < count) {
            chosen += step;
        }
        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        if (key >= KEY_FIRST_SCREEN && key < KEY_FIRST_SCREEN + count) {
            chosen = key - KEY_FIRST_SCREEN;
            key = '\n';
        }
        if (key == '\n') {
            result = change_screen(sizes[chosen]);
            desktop_get_size(&width, &height);
        }
    }
}
