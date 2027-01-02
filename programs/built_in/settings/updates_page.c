#include "computer.h"
#include "files.h"
#include "pages.h"
#include "window.h"

void updates_show() {
    static struct ComputerDetails computer;
    bool may_update;

    while (true) {
        computer_details(&computer);
        may_update = computer.is_admin && computer.user[0] != '\0';
        window_clear("Settings - updates");
        window_text(1, 2, "Folf-OS", LIGHT_GRAY, BLACK);
        window_text(12, 2, computer.version, WHITE, BLACK);
        int column = 1;
        if (may_update) {
            column = window_button(column, 4, "Look for an update", 'u', false);
            column = window_button(column, 4, "Back to the version before", 'b', false);
        }
        window_button(column, 4, "Close", KEY_ESCAPE, false);
        window_row(window_rows - 1, may_update ? "U and B work too, in a new window. Esc goes back."
            : computer.user[0] == '\0' ? "Updates need an installed Folf-OS. Esc goes back." : "Only admins can update. Esc goes back.", LIGHT_GRAY, BLACK);
        window_show();

        int key = window_read_key();
        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        if (may_update && (key == 'u' || key == 'b')) {
            window_open("update", key == 'b' ? "back" : "");
        }
    }
}
