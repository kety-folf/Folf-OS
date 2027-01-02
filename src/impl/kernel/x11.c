#include "x11.h"
#include "desktop.h"
#include "string.h"
#include "tasks.h"

#include <stddef.h>

#define SERVER_NAME "/tmp/.X11-unix/X0"
#define NAME_LENGTH (sizeof(SERVER_NAME) - 1)

bool x11_is_server(struct SocketAddress* address) {
    // names that start with a zero aren't files
    bool is_path = address->name_length == NAME_LENGTH && memcmp(address->name, SERVER_NAME, NAME_LENGTH) == 0;

    if (is_path) {
        address->name[0] = '\0';
        memcpy(address->name + 1, SERVER_NAME, NAME_LENGTH);
        address->name_length = NAME_LENGTH + 1;
    }
    return is_path || (address->name_length == NAME_LENGTH + 1 && address->name[0] == '\0' && memcmp(address->name + 1, SERVER_NAME, NAME_LENGTH) == 0);
}

bool x11_is_allowed() {
    return tasks_current()->identity == NULL;
}

bool x11_want() {
    return x11_is_allowed() && desktop_start_x11();
}
