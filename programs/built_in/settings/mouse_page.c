#include "mouse_options.h"
#include "pages.h"
#include "window.h"

#define KEY_FIRST_SPEED '1'

static const char* message;

static void draw(const struct MouseOptions* options) {
    int column = 12;

    window_clear("Settings - mouse");
    window_text(1, 2, "Speed", LIGHT_GRAY, BLACK);
    for (int i = 1; i <= MOUSE_SPEEDS; i++) {
        char text[2] = { '0' + i, '\0' };

        column = window_button(column, 2, text, KEY_FIRST_SPEED + i - 1, options->speed == i);
    }
    window_text(1, 4, "Wheel", LIGHT_GRAY, BLACK);
    column = window_button(12, 4, "Normal", 'n', !options->is_wheel_reversed);
    window_button(column, 4, "Reversed", 'v', options->is_wheel_reversed);
    window_text(1, 6, "Click with", LIGHT_GRAY, BLACK);
    column = window_button(12, 6, "Left button", 'l', !options->is_left_handed);
    window_button(column, 6, "Right button", 'r', options->is_left_handed);
    window_button(1, 8, "Back", KEY_ESCAPE, false);
    window_row(window_rows - 1, message != NULL ? message : "1 to 5, N, V, L and R work too. Esc goes back.", message != NULL ? YELLOW : LIGHT_GRAY, BLACK);
    window_show();
}

void mouse_show() {
    struct MouseOptions options;

    message = NULL;
    mouse_load(&options);
    while (true) {
        draw(&options);
        int key = window_read_key();

        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        if (key == KEY_LEFT && options.speed > 1) {
            options.speed--;
        } else if (key == KEY_RIGHT && options.speed < MOUSE_SPEEDS) {
            options.speed++;
        } else if (key >= KEY_FIRST_SPEED && key < KEY_FIRST_SPEED + MOUSE_SPEEDS) {
            options.speed = key - KEY_FIRST_SPEED + 1;
        } else if (key == 'n' || key == 'v') {
            options.is_wheel_reversed = key == 'v';
        } else if (key == 'l' || key == 'r') {
            options.is_left_handed = key == 'r';
        } else {
            continue;
        }
        bool is_used = mouse_use(&options);
        message = !is_used ? "That didn't work." : mouse_save(&options) ? NULL : "Couldn't save this for next time.";
    }
}
