#include "x11/x.h"

#include "computer.h"

// The desktop starts this when a Linux program wants a window, and it ends by itself.

uint32_t server_time() {
    uint32_t time = time_ms();

    return time == 0 ? 1 : time;
}

// The big window behind all others is as big as the screen.
bool windows_use_screen() {
    static struct ComputerDetails computer;

    if (!computer_details(&computer) || computer.screen_width == 0) {
        return false;
    }
    window_set_size(&root, computer.screen_width, computer.screen_height);
    return true;
}

int main() {
    if (!windows_use_screen() || !clients_start()) {
        print("This is for Linux programs that have windows. It starts by itself.\n");
        return 1;
    }
    windows_start();
    manager_start();
    while (true) {
        clients_wait();
        manager_take_events();
        clients_read();
        clients_remove_ended();
        input_check_pointer();
        windows_show();
        clients_write();
    }
}
