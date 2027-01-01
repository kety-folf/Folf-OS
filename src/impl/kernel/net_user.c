#include "net_user.h"
#include "net.h"
#include "tasks.h"

#include <stddef.h>

static const struct Task* user = NULL;

bool net_take() {
    if (user != NULL) {
        return false;
    }
    user = tasks_current();
    return true;
}

void net_release() {
    user = NULL;
}

void net_idle() {
    if (user == NULL || user == tasks_current()) {
        net_poll();
    }
}
