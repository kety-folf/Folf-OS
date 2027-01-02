#include "x.h"

#include "pixels.h"

// The mouse, the keyboard, and who gets what they do

#define BUTTON_BITS 0x1F00 // in what is held down
#define KEY_BITS 0xFF

static int mouse_x; // on the screen
static int mouse_y;
static uint32_t buttons; // as in events: 0x100 is the first
static uint32_t held_keys; // Shift, Ctrl etc.
static uint8_t down[32]; // a bit for each key
static struct Window* under = &root; // the innermost window at the mouse
static struct Window* event_window; // the child of the root that the last event was for, or NULL

static struct Window* focus; // who gets the keys, or NULL
static uint8_t focus_revert;
static uint32_t focus_time;

// One program can get everything for some time, like while its menu is open.
struct Grab {
    struct Client* client; // NULL if there is none
    struct Window* window;
    uint32_t mask;
    bool has_owner_events; // its own windows still get theirs
    bool is_until_release; // of the last button or key
    uint8_t key;
};
static struct Grab mouse_grab;
static struct Grab key_grab;

// ---- Sending ----

static void fill_event(uint8_t event[32], const struct Window* source, const struct Window* window) {
    int x;
    int y;
    const struct Window* child = NULL;

    if (source != window && window_is_inside(source, window)) {
        for (child = source; child->parent != window; child = child->parent) {
        }
    }
    window_place(window, &x, &y);
    set32(event + 4, server_time());
    set32(event + 8, ROOT_ID);
    set32(event + 12, window->thing.id);
    set32(event + 16, child != NULL ? child->thing.id : 0);
    set16(event + 20, mouse_x);
    set16(event + 22, mouse_y);
    set16(event + 24, mouse_x - x);
    set16(event + 26, mouse_y - y);
    set16(event + 28, held_keys | buttons);
}

static struct Window* deliver(struct Window* source, struct Window* last, const struct Client* only, uint32_t mask, uint8_t event[32], struct Client** who) {
    for (struct Window* window = source; window != NULL; window = window->parent) {
        bool is_done = false;

        for (struct Listener* listener = window->listeners; listener != NULL; listener = listener->next) {
            if (listener->mask & mask && (only == NULL || listener->client == only)) {
                fill_event(event, source, window);
                send_event(listener->client, event);
                is_done = true;
                if (who != NULL) {
                    *who = listener->client;
                }
            }
        }
        if (is_done) {
            return window;
        }
        if (window == last || window->no_propagate & mask) {
            break;
        }
    }
    return NULL;
}

// Something from the mouse or keyboard while a program gets everything
static void deliver_to_grab(const struct Grab* grab, struct Window* source, struct Window* last, uint32_t mask, uint8_t event[32]) {
    if (grab->has_owner_events && source != NULL && deliver(source, last, grab->client, mask, event, NULL) != NULL) {
        return;
    }
    if (grab->mask & mask) {
        fill_event(event, under, grab->window);
        send_event(grab->client, event);
    }
}

// ---- Windows that are entered and left ----

static void tell_crossing(struct Window* window, uint8_t code, uint8_t detail, struct Window* source) {
    uint8_t event[32] = { code, detail };

    if (code == FOCUS_IN || code == FOCUS_OUT) {
        set32(event + 4, window->thing.id);
        tell_listeners(window, WANTS_FOCUS, event);
        return;
    }
    fill_event(event, source, window);
    event[30] = 0;
    event[31] = 2 | (focus != NULL && window_is_inside(window, focus));
    uint32_t mask = code == ENTER ? WANTS_ENTER : WANTS_LEAVE;
    if (mouse_grab.client == NULL) {
        tell_listeners(window, mask, event);
        return;
    }
    const struct Listener* listener = window_listener(window, mouse_grab.client);
    if ((mouse_grab.has_owner_events && listener != NULL && listener->mask & mask) || (window == mouse_grab.window && mouse_grab.mask & mask)) {
        send_event(mouse_grab.client, event);
    }
}

enum { ANCESTOR, VIRTUAL, INFERIOR, NONLINEAR, NONLINEAR_VIRTUAL };

static void tell_inner(struct Window* window, const struct Window* common, uint8_t code, uint8_t detail, struct Window* source) {
    if (window == NULL || window == common) {
        return;
    }
    tell_inner(window->parent, common, code, detail, source);
    tell_crossing(window, code, detail, source);
}

static void cross(struct Window* from, struct Window* to, uint8_t leave, uint8_t enter) {
    struct Window* common = from;

    if (from == to) {
        return;
    }
    while (!window_is_inside(to, common)) {
        common = common->parent;
    }
    bool is_outward = common == to;
    bool is_inward = common == from;
    tell_crossing(from, leave, is_outward ? ANCESTOR : is_inward ? INFERIOR : NONLINEAR, from);
    for (struct Window* window = from; !is_inward && window->parent != common; window = window->parent) {
        tell_crossing(window->parent, leave, is_outward ? VIRTUAL : NONLINEAR_VIRTUAL, from);
    }
    if (!is_outward) {
        tell_inner(to->parent, common, enter, is_inward ? VIRTUAL : NONLINEAR_VIRTUAL, to);
    }
    tell_crossing(to, enter, is_outward ? INFERIOR : is_inward ? ANCESTOR : NONLINEAR, to);
}

static bool has_point(const struct Window* window, int x, int y) {
    return window->is_mapped && x >= window->x && y >= window->y && x < window->x + window->width + 2 * window->border
        && y < window->y + window->height + 2 * window->border;
}

static struct Window* find_under() {
    struct Window* found = NULL;

    // menus are always on top, and the rest depends on Folf-OS
    for (struct Window* window = root.top; window != NULL && found == NULL; window = window->below) {
        found = window->is_menu && has_point(window, mouse_x, mouse_y) ? window : NULL;
    }
    if (found == NULL && event_window != NULL && has_point(event_window, mouse_x, mouse_y)) {
        found = event_window;
    }
    if (found == NULL) {
        return &root;
    }
    int x = mouse_x - found->x - found->border;
    int y = mouse_y - found->y - found->border;
    while (true) {
        struct Window* child = found->top;

        while (child != NULL && !has_point(child, x, y)) {
            child = child->below;
        }
        if (child == NULL || x < 0 || y < 0 || x >= found->width || y >= found->height) {
            return found;
        }
        x -= child->x + child->border;
        y -= child->y + child->border;
        found = child;
    }
}

void input_check_pointer() {
    struct Window* now = find_under();

    if (now != under) {
        struct Window* before = under;

        under = now;
        cross(before, now, LEAVE, ENTER);
    }
    manager_set_pointer(under);
}

// ---- The mouse ----

static void end_mouse_grab() {
    mouse_grab.client = NULL;
    input_check_pointer();
}

static const struct PassiveGrab* find_passive(const struct Window* window, bool is_key, uint8_t detail) {
    const struct PassiveGrab* found = window->parent != NULL ? find_passive(window->parent, is_key, detail) : NULL;

    for (const struct PassiveGrab* grab = window->grabs; grab != NULL && found == NULL; grab = grab->next) {
        if (grab->is_key == is_key && (grab->detail == 0 || grab->detail == detail) && (grab->held == ANY_HELD || grab->held == held_keys)) {
            found = grab;
        }
    }
    return found;
}

static struct Window* find_passive_window(struct Window* window, const struct PassiveGrab* wanted) {
    for (; window != NULL; window = window->parent) {
        for (const struct PassiveGrab* grab = window->grabs; grab != NULL; grab = grab->next) {
            if (grab == wanted) {
                return window;
            }
        }
    }
    return &root;
}

static void handle_button(uint8_t button, bool is_down) {
    uint8_t event[32] = { is_down ? BUTTON_PRESS : BUTTON_RELEASE, button };
    uint32_t mask = is_down ? WANTS_BUTTON_PRESS : WANTS_BUTTON_RELEASE;
    uint32_t bit = 0x80u << button;

    event[30] = 1;
    if (mouse_grab.client == NULL && is_down) {
        const struct PassiveGrab* passive = find_passive(under, false, button);

        if (passive != NULL) {
            mouse_grab = (struct Grab) { passive->client, find_passive_window(under, passive), passive->mask, passive->has_owner_events, true, 0 };
        }
    }
    if (mouse_grab.client != NULL) {
        deliver_to_grab(&mouse_grab, under, NULL, mask, event);
    } else {
        struct Client* client = NULL;
        struct Window* window = deliver(under, NULL, NULL, mask, event, &client);

        if (window != NULL && is_down) {
            // until it is released, everything else goes to the same program
            uint32_t wanted = window_listener(window, client)->mask;

            mouse_grab = (struct Grab) { client, window, wanted, (wanted & WANTS_OWNER_GRAB) != 0, true, 0 };
        }
    }
    buttons = is_down ? buttons | bit : buttons & ~bit;
    if (buttons == 0 && mouse_grab.client != NULL && mouse_grab.is_until_release) {
        end_mouse_grab();
    }
}

static void handle_motion() {
    uint8_t event[32] = { MOTION };
    uint32_t mask = WANTS_MOTION | buttons | (buttons != 0 ? WANTS_BUTTON_MOTION : 0); // their numbers are the same

    event[30] = 1;
    if (mouse_grab.client != NULL) {
        deliver_to_grab(&mouse_grab, under, NULL, mask, event);
    } else {
        deliver(under, NULL, NULL, mask, event, NULL);
    }
}

// ---- The keyboard ----

#define SHIFT_LEFT 50
#define SHIFT_RIGHT 62
#define CAPS_LOCK 66
#define CONTROL_LEFT 37
#define CONTROL_RIGHT 105
#define ALT_LEFT 64
#define ALT_RIGHT 108
#define FIRST_KEY 8
#define MOST_KEY 255

static uint8_t find_key(uint32_t key) {
    static const uint8_t extended[][2] = {
        { 0x1C, 104 }, { 0x1D, CONTROL_RIGHT }, { 0x35, 106 }, { 0x37, 107 }, { 0x38, ALT_RIGHT }, { 0x47, 110 }, { 0x48, 111 }, { 0x49, 112 },
        { 0x4B, 113 }, { 0x4D, 114 }, { 0x4F, 115 }, { 0x50, 116 }, { 0x51, 117 }, { 0x52, 118 }, { 0x53, 119 }, { 0x5B, 133 }, { 0x5C, 134 }, { 0x5D, 135 },
    };

    if (!(key & PIXELS_EXTENDED_KEY)) {
        return key >= 1 && key <= 0x58 ? key + 8 : 0;
    }
    for (size_t i = 0; i < sizeof(extended) / sizeof(extended[0]); i++) {
        if (extended[i][0] == (key & KEY_BITS)) {
            return extended[i][1];
        }
    }
    return 0;
}

static bool is_key_down(uint8_t key) {
    return down[key / 8] >> key % 8 & 1;
}

static bool is_modifier(uint8_t key) {
    return key == SHIFT_LEFT || key == SHIFT_RIGHT || key == CAPS_LOCK || key == CONTROL_LEFT || key == CONTROL_RIGHT || key == ALT_LEFT || key == ALT_RIGHT;
}

static uint32_t find_modifiers() {
    return (is_key_down(SHIFT_LEFT) || is_key_down(SHIFT_RIGHT) ? PIXELS_SHIFT : 0)
        | (is_key_down(CONTROL_LEFT) || is_key_down(CONTROL_RIGHT) ? PIXELS_CONTROL : 0) | (is_key_down(ALT_LEFT) || is_key_down(ALT_RIGHT) ? PIXELS_ALT : 0);
}

static void send_key(uint8_t key, bool is_down) {
    uint8_t event[32] = { is_down ? KEY_PRESS : KEY_RELEASE, key };
    uint32_t mask = is_down ? WANTS_KEY_PRESS : WANTS_KEY_RELEASE;
    struct Window* source = focus == NULL ? NULL : window_is_inside(under, focus) ? under : focus;

    event[30] = 1;
    if (key_grab.client == NULL && is_down && source != NULL) {
        const struct PassiveGrab* passive = find_passive(source, true, key);

        if (passive != NULL) {
            key_grab = (struct Grab) { passive->client, find_passive_window(source, passive), passive->mask, passive->has_owner_events, true, key };
        }
    }
    if (key_grab.client != NULL) {
        deliver_to_grab(&key_grab, source, focus, mask, event);
    } else if (source != NULL) {
        deliver(source, focus, NULL, mask, event, NULL);
    }
    down[key / 8] = is_down ? down[key / 8] | 1 << key % 8 : down[key / 8] & ~(1 << key % 8);
    if (key_grab.client != NULL && key_grab.is_until_release && !is_down && key == key_grab.key) {
        key_grab.client = NULL;
    }
}

static void handle_key(uint32_t number, bool is_down, uint32_t held) {
    uint8_t key = find_key(number);

    if (key == 0 || (!is_down && !is_key_down(key))) {
        return;
    }
    // events say what was held before this key
    held_keys = is_modifier(key) ? find_modifiers() | (held_keys & PIXELS_CAPS_LOCK) : held;
    if (is_down && is_key_down(key)) {
        if (is_modifier(key)) {
            return;
        }
        send_key(key, false); // that is how programs know that it repeats
    }
    send_key(key, is_down);
    held_keys = find_modifiers() | (held & PIXELS_CAPS_LOCK);
}

static void release_keys() {
    for (int key = FIRST_KEY; key <= MOST_KEY; key++) {
        if (is_key_down(key)) {
            send_key(key, false);
        }
    }
    held_keys &= PIXELS_CAPS_LOCK;
}

static void set_focus(struct Window* window) {
    struct Window* before = focus;

    if (before == window) {
        return;
    }
    focus = window;
    cross(before != NULL ? before : &root, window != NULL ? window : &root, FOCUS_OUT, FOCUS_IN);
}

void input_focus_toplevel(struct Window* window, bool has_keys) {
    if (has_keys) {
        if (focus == NULL || !window_is_inside(focus, window)) {
            set_focus(window);
        }
    } else if (focus != NULL && window_is_inside(focus, window)) {
        release_keys();
        set_focus(NULL);
    }
}

// ---- What happened ----

void input_handle(struct Window* window, uint32_t kind, int x, int y, uint32_t key, uint32_t held) {
    bool is_moved = x != mouse_x || y != mouse_y;

    if (kind == PIXELS_KEY_DOWN || kind == PIXELS_KEY_UP) {
        handle_key(key, kind == PIXELS_KEY_DOWN, held);
        return;
    }
    event_window = kind == PIXELS_LEFT || kind == PIXELS_CLICK_OUTSIDE ? NULL : window;
    mouse_x = x;
    mouse_y = y;
    held_keys = held;
    input_check_pointer();
    if (is_moved && kind != PIXELS_CLICK_OUTSIDE && (kind != PIXELS_LEFT || mouse_grab.client != NULL)) {
        handle_motion();
    }
    if (kind == PIXELS_BUTTON_DOWN || kind == PIXELS_BUTTON_UP) {
        handle_button(key, kind == PIXELS_BUTTON_DOWN);
    }
    if (kind == PIXELS_CLICK_OUTSIDE && mouse_grab.client != NULL) {
        // so that menus close
        handle_button(key, true);
        handle_button(key, false);
    }
}

void input_window_gone(struct Window* window) {
    if (event_window == window) {
        event_window = NULL;
    }
    if (window_is_inside(under, window)) {
        under = window->parent != NULL ? window->parent : &root;
        under = window_is_viewable(under) ? under : &root;
    }
    if (mouse_grab.client != NULL && window_is_inside(mouse_grab.window, window)) {
        mouse_grab.client = NULL;
    }
    if (key_grab.client != NULL && window_is_inside(key_grab.window, window)) {
        key_grab.client = NULL;
    }
    if (focus != NULL && window_is_inside(focus, window)) {
        struct Window* next = focus_revert == 2 ? window->parent : window_toplevel(window);

        set_focus(next == NULL || next == &root || window_is_inside(next, window) || !window_is_viewable(next) ? NULL : next);
    }
}

void input_forget_client(const struct Client* client) {
    if (key_grab.client == client) {
        key_grab.client = NULL;
    }
    if (mouse_grab.client == client) {
        mouse_grab.client = NULL;
    }
}

// ---- Requests ----

void request_send_event(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    uint32_t mask = get32(request->data + 8);
    struct Window* window = id == 0 ? under : id == 1 ? focus : window_find(request, id);
    uint8_t event[32];

    if (window == NULL) {
        return;
    }
    memcpy(event, request->data + 12, 32);
    if (window == &root && event[0] == CLIENT_MESSAGE) {
        struct Window* about = (struct Window*) things_find(get32(event + 4), IS_WINDOW);

        if (about != NULL) {
            manager_message(about, get32(event + 8), event + 12);
        }
    }
    event[0] |= 0x80;
    if (mask == 0) {
        if (window->thing.client != NULL) {
            send_event(window->thing.client, event);
        }
        return;
    }
    while (window != NULL && tell_listeners(window, mask, event) == 0 && request->detail != 0) {
        window = window->no_propagate & mask ? NULL : window->parent;
    }
}

static void answer_grab(const struct Request* request, struct Grab* grab, struct Window* window, uint32_t mask) {
    uint8_t problem = grab->client != NULL && grab->client != request->client ? 1 : !window_is_viewable(window) ? 3 : 0;

    if (problem == 0) {
        *grab = (struct Grab) { request->client, window, mask, request->detail != 0, false, 0 };
    }
    answer(request, problem, 0);
}

void request_grab_pointer(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window != NULL) {
        answer_grab(request, &mouse_grab, window, get16(request->data + 8));
    }
}

void request_grab_keyboard(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window != NULL) {
        answer_grab(request, &key_grab, window, WANTS_KEY_PRESS | WANTS_KEY_RELEASE);
    }
}

void request_ungrab_pointer(const struct Request* request) {
    if (mouse_grab.client == request->client) {
        end_mouse_grab();
    }
}

void request_ungrab_keyboard(const struct Request* request) {
    if (key_grab.client == request->client) {
        key_grab.client = NULL;
    }
}

void request_change_grab(const struct Request* request) {
    if (mouse_grab.client == request->client) {
        mouse_grab.mask = get16(request->data + 12);
    }
}

// The requests for buttons and keys have the same things at other places.
void request_grab_button(const struct Request* request) {
    bool is_key = request->code == 33;
    struct Window* window = window_find(request, get32(request->data + 4));
    uint8_t detail = is_key ? request->data[10] : request->data[20];
    uint16_t held = get16(request->data + (is_key ? 8 : 22));

    if (window == NULL) {
        return;
    }
    for (struct PassiveGrab* grab = window->grabs; grab != NULL; grab = grab->next) {
        if (grab->is_key == is_key && grab->detail == detail && grab->held == held) {
            if (grab->client != request->client) {
                fail(request, BAD_ACCESS, 0);
                return;
            }
            grab->mask = is_key ? WANTS_KEY_PRESS | WANTS_KEY_RELEASE : get16(request->data + 8);
            grab->has_owner_events = request->detail;
            return;
        }
    }
    struct PassiveGrab* grab = x_need(sizeof(*grab));
    *grab = (struct PassiveGrab) { window->grabs, request->client, is_key, detail, held,
        is_key ? WANTS_KEY_PRESS | WANTS_KEY_RELEASE : get16(request->data + 8), request->detail != 0 };
    window->grabs = grab;
}

void request_ungrab_button(const struct Request* request) {
    bool is_key = request->code == 34;
    struct Window* window = window_find(request, get32(request->data + 4));
    uint16_t held = get16(request->data + 8);

    if (window == NULL) {
        return;
    }
    for (struct PassiveGrab** place = &window->grabs; *place != NULL;) {
        struct PassiveGrab* grab = *place;

        if (grab->is_key == is_key && grab->client == request->client && (request->detail == 0 || grab->detail == request->detail)
            && (held == ANY_HELD || grab->held == held)) {
            *place = grab->next;
            x_free(grab);
        } else {
            place = &grab->next;
        }
    }
}

// Where it is while it isn't in a window of ours
void input_see_pointer(int x, int y) {
    if (event_window == NULL) {
        mouse_x = x;
        mouse_y = y;
    }
}

void request_query_pointer(const struct Request* request) {
    const struct Window* window = window_find(request, get32(request->data + 4));
    uint8_t event[32];

    if (window == NULL) {
        return;
    }
    fill_event(event, under, window);
    uint8_t* data = answer(request, 1, 0);
    set32(data + 8, ROOT_ID);
    memcpy(data + 12, event + 16, 14);
}

void request_motion_events(const struct Request* request) {
    if (window_find(request, get32(request->data + 4)) != NULL) {
        answer(request, 0, 0); // none are kept
    }
}

void request_set_focus(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    struct Window* window = id <= 1 ? NULL : window_find(request, id);

    if (id > 1 && window == NULL) {
        return;
    }
    if (window != NULL && !window_is_viewable(window)) {
        fail(request, BAD_MATCH, id);
        return;
    }
    uint32_t time = get32(request->data + 8);
    time = time == 0 ? server_time() : time;
    if ((int32_t) (time - focus_time) < 0) {
        return;
    }
    focus_time = time;
    focus_revert = request->detail;
    if (window != NULL && window != &root && (focus == NULL || window_toplevel(focus) != window_toplevel(window))) {
        manager_raise(window_toplevel(window));
    }
    set_focus(window);
}

void request_get_focus(const struct Request* request) {
    uint8_t* data = answer(request, focus_revert, 0);

    set32(data + 8, focus != NULL ? focus->thing.id : 0);
}

void request_query_keymap(const struct Request* request) {
    uint8_t* data = answer(request, 0, 8);

    memcpy(data + 8, down, sizeof(down));
}

// What each key means, without and with Shift
static void find_symbols(uint8_t key, uint32_t symbols[2]) {
    // the keys from 10 to 61, as on a keyboard from the US
    static const char normal[] = "1234567890-=\b\tqwertyuiop[]\n\001asdfghjkl;'`\001\\zxcvbnm,./";
    static const char shifted[] = "!@#$%^&*()_+\b\tQWERTYUIOP{}\n\001ASDFGHJKL:\"~\001|ZXCVBNM<>?";
    static const struct {
        uint8_t key;
        uint16_t symbol;
    } others[] = {
        { 9, 0xFF1B }, { 22, 0xFF08 }, { 23, 0xFF09 }, { 36, 0xFF0D }, { 37, 0xFFE3 }, { 50, 0xFFE1 }, { 62, 0xFFE2 }, { 63, 0xFFAA }, { 64, 0xFFE9 },
        { 65, 0x20 }, { 66, 0xFFE5 }, { 67, 0xFFBE }, { 68, 0xFFBF }, { 69, 0xFFC0 }, { 70, 0xFFC1 }, { 71, 0xFFC2 }, { 72, 0xFFC3 }, { 73, 0xFFC4 },
        { 74, 0xFFC5 }, { 75, 0xFFC6 }, { 76, 0xFFC7 }, { 77, 0xFF7F }, { 78, 0xFF14 }, { 79, 0xFFB7 }, { 80, 0xFFB8 }, { 81, 0xFFB9 }, { 82, 0xFFAD },
        { 83, 0xFFB4 }, { 84, 0xFFB5 }, { 85, 0xFFB6 }, { 86, 0xFFAB }, { 87, 0xFFB1 }, { 88, 0xFFB2 }, { 89, 0xFFB3 }, { 90, 0xFFB0 }, { 91, 0xFFAE },
        { 94, '<' }, { 95, 0xFFC8 }, { 96, 0xFFC9 }, { 104, 0xFF8D }, { 105, 0xFFE4 }, { 106, 0xFFAF }, { 107, 0xFF61 }, { 108, 0xFFEA }, { 110, 0xFF50 },
        { 111, 0xFF52 }, { 112, 0xFF55 }, { 113, 0xFF51 }, { 114, 0xFF53 }, { 115, 0xFF57 }, { 116, 0xFF54 }, { 117, 0xFF56 }, { 118, 0xFF63 },
        { 119, 0xFFFF }, { 133, 0xFFEB }, { 134, 0xFFEC }, { 135, 0xFF67 },
    };

    symbols[0] = 0;
    symbols[1] = 0;
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        if (others[i].key == key) {
            symbols[0] = others[i].symbol;
            symbols[1] = key == 23 ? 0xFE20 : key == 94 ? '>' : 0; // Shift and Tab goes back
            return;
        }
    }
    if (key >= 10 && key < 10 + sizeof(normal) - 1 && normal[key - 10] >= ' ') {
        symbols[0] = normal[key - 10];
        symbols[1] = shifted[key - 10];
    }
}

void request_keyboard_mapping(const struct Request* request) {
    int first = request->data[4];
    int count = request->data[5];

    if (first < FIRST_KEY || first + count > MOST_KEY + 1) {
        fail(request, BAD_VALUE, first);
        return;
    }
    uint8_t* data = answer(request, 2, count * 8);
    for (int i = 0; i < count; i++) {
        uint32_t symbols[2];

        find_symbols(first + i, symbols);
        set32(data + 32 + i * 8, symbols[0]);
        set32(data + 36 + i * 8, symbols[1]);
    }
}

void request_modifier_mapping(const struct Request* request) {
    static const uint8_t keys[16] = { SHIFT_LEFT, SHIFT_RIGHT, CAPS_LOCK, 0, CONTROL_LEFT, CONTROL_RIGHT, ALT_LEFT, ALT_RIGHT };
    uint8_t* data = answer(request, 2, sizeof(keys));

    memcpy(data + 32, keys, sizeof(keys));
}

void request_pointer_mapping(const struct Request* request) {
    uint8_t* data = answer(request, 5, 5);

    for (int i = 0; i < 5; i++) {
        data[32 + i] = i + 1;
    }
}

// ---- Pointers ----

void cursor_release(struct Cursor* cursor) {
    if (cursor != NULL && --cursor->users == 0) {
        x_free(cursor);
    }
}

struct Cursor* cursor_new(const struct Request* request, uint32_t id, uint32_t shape) {
    if (!clients_can_add(request, id)) {
        return NULL;
    }
    struct Cursor* cursor = x_need(sizeof(*cursor));
    cursor->users = 1;
    cursor->shape = shape;
    things_add(&cursor->thing, id, IS_CURSOR, request->client);
    return cursor;
}

void request_create_cursor(const struct Request* request) {
    cursor_new(request, get32(request->data + 4), PIXELS_ARROW);
}

// Programs take their pointers from a font. Folf-OS has the most important ones.
void request_create_glyph_cursor(const struct Request* request) {
    const struct Font* font = font_find(request, get32(request->data + 8));
    uint32_t shape = PIXELS_ARROW;

    if (font == NULL) {
        return;
    }
    switch (font->is_for_cursors ? get16(request->data + 16) : 0) {
        case 152: shape = PIXELS_TEXT; break;
        case 70:
        case 96:
        case 108: shape = PIXELS_LEFT_RIGHT; break;
        case 16:
        case 116:
        case 138: shape = PIXELS_UP_DOWN; break;
        case 14:
        case 134: shape = PIXELS_FALLING; break;
        case 12:
        case 136: shape = PIXELS_RISING; break;
    }
    cursor_new(request, get32(request->data + 4), shape);
}

void request_free_cursor(const struct Request* request) {
    struct Thing* cursor = things_find(get32(request->data + 4), IS_CURSOR);

    if (cursor == NULL) {
        fail(request, BAD_CURSOR, get32(request->data + 4));
        return;
    }
    things_remove(cursor);
    cursor_release((struct Cursor*) cursor);
}
