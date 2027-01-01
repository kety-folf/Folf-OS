#include "web_call.h"
#include "http.h"
#include "keyboard.h"
#include "net.h"
#include "net_user.h"
#include "open_files.h"
#include "string.h"
#include "tasks.h"
#include "user_memory.h"

#include <stdbool.h>
#include <stddef.h>

#define KEY_ESCAPE 27

static const char enough[] = "there is no room for more";

// Only one program at a time gets here, because of net_take. Its memory can't
// change meanwhile, because it is waiting for us.
static uint8_t* data;
static struct WebAnswer* answer;

static const char* take(const uint8_t* more, uint32_t length) {
    uint32_t room = answer->room - answer->size;
    uint32_t fits = length < room ? length : room;

    memcpy(data + answer->size, more, fits);
    answer->size += fits;
    answer->is_cut = fits < length;
    return answer->is_cut ? enough : NULL;
}

static bool should_stop() {
    // other keys do nothing while loading, so they must not do something later
    while (tasks_current() == tasks_foreground() && keyboard_has_typed()) {
        if (keyboard_read_char() == KEY_ESCAPE) {
            return true;
        }
    }
    return tasks_current()->is_stop_wanted;
}

// What doesn't fit is left out.
static void copy_text(char* to, size_t size, const char* from) {
    size_t length = strlen(from);

    if (length > size - 1) {
        length = size - 1;
    }
    memcpy(to, from, length);
    to[length] = '\0';
}

static const char* get(const char* text) {
    static const struct HttpHandlers handlers = { take, should_stop };
    static struct HttpUrl url;

    const char* problem = http_read_url(text, &url);
    if (problem != NULL) {
        return problem;
    }
    enum NetResult result = net_connect();
    if (result != NET_OK) {
        return net_error(result);
    }

    problem = http_get(&url, &handlers);
    if (problem != NULL && problem != enough) {
        return problem;
    }
    http_last_address(answer->address, sizeof(answer->address));
    copy_text(answer->type, sizeof(answer->type), http_last_type());
    return NULL;
}

int64_t web_call_get(uint64_t url_address, uint64_t data_address, uint64_t answer_address) {
    static char text[HTTP_HOST_SIZE + HTTP_PATH_SIZE + 20];

    if (!user_memory_check(answer_address, sizeof(struct WebAnswer), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    struct WebAnswer* wanted = (struct WebAnswer*) answer_address;
    uint32_t room = wanted->room;
    if (!user_memory_check(data_address, room, true)) {
        return PROBLEM_BAD_ADDRESS;
    }

    memset(wanted, 0, sizeof(*wanted));
    wanted->room = room;
    if (!net_take()) {
        copy_text(wanted->problem, sizeof(wanted->problem), "another window is using the network");
        return PROBLEM_WEB;
    }

    const char* problem = "the address is too long";
    data = (uint8_t*) data_address;
    answer = wanted;
    if (user_memory_copy_text(url_address, text, sizeof(text))) {
        problem = get(text);
    }
    net_release();

    if (problem != NULL) {
        copy_text(wanted->problem, sizeof(wanted->problem), problem);
        return PROBLEM_WEB;
    }
    return 0;
}
