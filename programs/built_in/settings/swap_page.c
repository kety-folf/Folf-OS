#include "ask.h"
#include "pages.h"
#include "swap.h"
#include "words.h"

#define PAGE "Settings - swap file"
#define SIZE_TEXT 24

static void draw(const struct SwapDetails* details, const char* result, bool is_busy) {
    char size[SIZE_TEXT] = "";
    char used[SIZE_TEXT] = "";
    int column = 1;

    window_clear(PAGE);
    window_text(1, 2, "When the memory is full, programs can use the disk too.", LIGHT_GRAY, BLACK);
    window_text(1, 4, "Size", LIGHT_GRAY, BLACK);
    window_text(1, 5, "In use", LIGHT_GRAY, BLACK);
    if (details->size != 0) {
        add_size(size, SIZE_TEXT, details->size);
        add_size(used, SIZE_TEXT, details->used);
    }
    window_text(10, 4, details->size != 0 ? size : "Off", WHITE, BLACK);
    window_text(10, 5, details->size != 0 ? used : "-", WHITE, BLACK);
    if (details->may_change && !is_busy) {
        if (details->size != 0) {
            column = window_button(column, 7, "Turn off", 'o', false);
        } else if (details->good_size != 0) {
            char name[SIZE_TEXT + 10] = "Turn on, ";

            add_size(name, sizeof(name), details->good_size);
            column = window_button(column, 7, name, 't', false);
        }
        if (details->most_size != 0) {
            column = window_button(column, 7, details->size != 0 ? "Change size" : "Other size", 's', false);
        }
    }
    if (!is_busy) {
        window_button(column, 7, "Back", KEY_ESCAPE, false);
    }
    window_row(window_rows - 1, is_busy ? "Working on it. This can take a few minutes." : result != NULL ? result
        : !details->is_installed ? "This needs an installed Folf-OS. Esc goes back."
        : !details->may_change ? "Only admins can change this. Esc goes back." : "Esc goes back.",
        is_busy || result != NULL ? YELLOW : LIGHT_GRAY, BLACK);
    window_show();
}

// Returns 0 if they changed their mind.
static uint64_t ask_size(const struct SwapDetails* details) {
    char question[64] = "Like 512M or 2G. At most ";
    char answer[12] = "";
    const char* wrong = NULL;

    add_size(question, sizeof(question), details->most_size);
    while (settings_ask(PAGE, "How big?", question, wrong, answer, sizeof(answer), false)) {
        uint64_t size = swap_read_size(answer);

        if (size != 0 && size <= details->most_size) {
            return size;
        }
        wrong = size != 0 ? "That doesn't fit." : "Type a number, and M or G after it.";
    }
    return 0;
}

void swap_show() {
    static struct SwapDetails details;
    const char* result = NULL;

    swap_details(&details, true);
    while (true) {
        draw(&details, result, false);

        int key = window_read_key();
        uint64_t size = 0;
        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        if (details.may_change && key == 's' && details.most_size != 0) {
            size = ask_size(&details);
        } else if (details.may_change && key == 't' && details.size == 0) {
            size = details.good_size;
        }
        if (size != 0 || (details.may_change && key == 'o' && details.size != 0)) {
            draw(&details, NULL, true);
            result = swap_change(size);
            result = result != NULL ? result : size != 0 ? "The swap file is on." : "The swap file is off.";
            swap_details(&details, true);
        } else {
            swap_details(&details, false); // it also changes while this is open
        }
    }
}
