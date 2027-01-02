#include "x.h"

#include "pixels.h"

// Windows directly on the desktop become windows of Folf-OS. Other systems have a program for
// that, the window manager, and it hears what programs want from properties on their windows.

static uint32_t wm_protocols;
static uint32_t wm_delete_window;
static uint32_t wm_take_focus;
static uint32_t wm_state;
static uint32_t net_wm_name;
static uint32_t net_active_window;
static uint32_t net_close_window;

void manager_start() {
    wm_protocols = atom_named("WM_PROTOCOLS");
    wm_delete_window = atom_named("WM_DELETE_WINDOW");
    wm_take_focus = atom_named("WM_TAKE_FOCUS");
    wm_state = atom_named("WM_STATE");
    net_wm_name = atom_named("_NET_WM_NAME");
    net_active_window = atom_named("_NET_ACTIVE_WINDOW");
    net_close_window = atom_named("_NET_CLOSE_WINDOW");

    const uint32_t supported[] = { net_wm_name, net_active_window, net_close_window };
    property_set(&root, atom_named("_NET_SUPPORTED"), ATOM_ATOM, 32, supported, sizeof(supported));
}

// ---- What programs want ----

static uint32_t read_value(const struct Property* property, uint32_t number) {
    return property != NULL && property->format == 32 && number * 4 + 4 <= property->size ? get32(property->data + number * 4) : 0;
}

static bool has_protocol(const struct Window* window, uint32_t protocol) {
    const struct Property* property = property_find(window, wm_protocols);

    for (uint32_t i = 0; property != NULL && i < property->size / 4; i++) {
        if (read_value(property, i) == protocol) {
            return true;
        }
    }
    return false;
}

static void send_protocol(const struct Window* window, uint32_t protocol) {
    uint8_t event[32] = { CLIENT_MESSAGE, 32 };

    set32(event + 4, window->thing.id);
    set32(event + 8, wm_protocols);
    set32(event + 12, protocol);
    set32(event + 16, server_time());
    send_event(window->thing.client, event);
}

static uint32_t next_character(const uint8_t** text, const uint8_t* end, bool is_utf8) {
    uint32_t character = *(*text)++;
    int more = !is_utf8 || character < 0xC0 ? 0 : character < 0xE0 ? 1 : character < 0xF0 ? 2 : 3;

    character &= more == 0 ? 0xFF : 0x3F >> more;
    for (; more > 0 && *text < end; more--) {
        character = character << 6 | (*(*text)++ & 0x3F);
    }
    return character;
}

static void read_title(const struct Window* window, char title[64]) {
    const struct Property* property = property_find(window, net_wm_name);
    bool is_utf8 = property != NULL;
    size_t size = 0;

    property = is_utf8 ? property : property_find(window, ATOM_WM_NAME);
    is_utf8 = is_utf8 || (property != NULL && property->type == atom_named("UTF8_STRING"));
    if (property != NULL && property->format == 8) {
        const uint8_t* text = property->data;
        const uint8_t* end = text + property->size;

        while (text < end && *text != 0 && size < 63) {
            title[size++] = font_letter(next_character(&text, end, is_utf8));
        }
    }
    title[size] = '\0';
    if (size == 0) {
        memcpy(title, "Linux program", 14);
    }
}

#define HAS_PLACE (1 | 4)
#define HAS_LEAST 16
#define HAS_MOST 32
#define HAS_STEP 64
#define HAS_BASE 256

static uint32_t read_limits(const struct Window* window, struct PixelWindow* real) {
    const struct Property* hints = property_find(window, ATOM_WM_NORMAL_HINTS);
    uint32_t flags = read_value(hints, 0);
    int border = 2 * window->border;

    if (flags & HAS_LEAST) {
        real->least_width = (int32_t) read_value(hints, 5) + border;
        real->least_height = (int32_t) read_value(hints, 6) + border;
    }
    if (flags & HAS_MOST) {
        real->most_width = smaller(read_value(hints, 7) & INT32_MAX, 32767) + border;
        real->most_height = smaller(read_value(hints, 8) & INT32_MAX, 32767) + border;
    }
    if (flags & HAS_STEP) {
        real->step_width = read_value(hints, 9);
        real->step_height = read_value(hints, 10);
        real->base_width = (int32_t) read_value(hints, flags & HAS_BASE ? 15 : 5) + border;
        real->base_height = (int32_t) read_value(hints, flags & HAS_BASE ? 16 : 6) + border;
    }
    return flags;
}

static void read_main(struct Window* window) {
    struct Window* main = (struct Window*) things_find(read_value(property_find(window, ATOM_WM_TRANSIENT_FOR), 0), IS_WINDOW);

    main = main != NULL ? window_toplevel(main) : NULL;
    window->main = main == &root || main == window ? NULL : main;
}

// ---- The real windows ----

static void use_real(struct Window* window, const struct PixelWindow* real) {
    window_set_place(window, real->x, real->y);
    window_set_size(window, real->width - 2 * window->border, real->height - 2 * window->border);
}

bool manager_open(struct Window* window) {
    struct PixelWindow real = { 0 };

    real.x = window->x;
    real.y = window->y;
    real.width = window->width + 2 * window->border;
    real.height = window->height + 2 * window->border;
    if (window->is_menu) {
        real.flags = PIXELS_MENU;
    } else {
        uint32_t flags = read_limits(window, &real);

        read_title(window, real.title);
        read_main(window);
        if (window->main != NULL && window->main->number != 0) {
            real.x = window->main->x + (window->main->width - window->width) / 2;
            real.y = window->main->y + (window->main->height - window->height) / 2;
        } else if (!(flags & HAS_PLACE) || (window->x == 0 && window->y == 0)) {
            real.x = PIXELS_ANYWHERE;
        }
    }
    int number = pixels_open(&real);
    if (number <= 0) {
        return false;
    }
    window->number = number;
    window->pointer = PIXELS_ARROW;
    if (!window->is_menu) {
        uint8_t state[8] = { 1 }; // it is open

        use_real(window, &real);
        property_set(window, wm_state, wm_state, 32, state, sizeof(state));
    }
    return true;
}

void manager_close(struct Window* window) {
    if (window->number != 0) {
        pixels_close(window->number);
        window->number = 0;
    }
}

void manager_configure(struct Window* window, bool is_moved, bool is_resized) {
    struct PixelWindow real = { 0 };

    if (window->number == 0) {
        return;
    }
    real.x = window->x;
    real.y = window->y;
    real.width = window->width + 2 * window->border;
    real.height = window->height + 2 * window->border;
    if (pixels_change(window->number, &real, (is_moved ? PIXELS_PLACE : 0) | (is_resized ? PIXELS_SIZE : 0)) >= 0 && !window->is_menu) {
        use_real(window, &real);
    }
}

void manager_raise(struct Window* window) {
    struct PixelWindow real = { 0 };

    if (window->number != 0) {
        pixels_change(window->number, &real, PIXELS_RAISE);
    }
}

void manager_property_changed(struct Window* window, uint32_t name) {
    struct PixelWindow real = { 0 };

    if (window->number == 0 || window->is_menu) {
        return;
    }
    if (name == ATOM_WM_NAME || name == net_wm_name) {
        read_title(window, real.title);
        pixels_change(window->number, &real, PIXELS_TITLE);
    } else if (name == ATOM_WM_NORMAL_HINTS) {
        read_limits(window, &real);
        pixels_change(window->number, &real, PIXELS_LIMITS);
    } else if (name == ATOM_WM_TRANSIENT_FOR) {
        read_main(window);
    }
}

void manager_show(struct Window* window) {
    const struct Pixmap* picture = window->picture;
    struct Box box = box_cut(window->damage, (struct Box) { 0, 0, picture->width, picture->height });

    if (!box_is_empty(box)) {
        struct PixelPart part = {
            box.left, box.top, box.right - box.left, box.bottom - box.top, picture->width,
            picture->pixels + (size_t) box.top * picture->width + box.left,
        };

        pixels_show(window->number, &part);
    }
}

void manager_set_pointer(const struct Window* window) {
    struct Window* toplevel = window_toplevel((struct Window*) window);

    if (toplevel == &root || toplevel->number == 0) {
        return;
    }
    while (window != &root && window->cursor == NULL) {
        window = window->parent;
    }
    struct PixelWindow real = { .pointer = window->cursor != NULL ? window->cursor->shape : PIXELS_ARROW };
    if (toplevel->pointer != real.pointer) {
        toplevel->pointer = real.pointer;
        pixels_change(toplevel->number, &real, PIXELS_POINTER);
    }
}

#define PATIENCE 2000 // ms

static void ask_to_close(struct Window* window) {
    uint32_t now = server_time();
    bool is_stuck = window->close_time != 0 && now - window->close_time > PATIENCE
        && (int32_t) (window->thing.client->last_time - window->close_time) <= 0;

    if (has_protocol(window, wm_delete_window) && !is_stuck) {
        send_protocol(window, wm_delete_window);
        window->close_time = now;
    } else {
        window->thing.client->is_ending = true; // there is no other way
    }
}

void manager_message(struct Window* window, uint32_t type, const uint8_t* data) {
    (void) data;
    window = window_toplevel(window);
    if (window == &root || window->number == 0) {
        return;
    }
    if (type == net_active_window) {
        manager_raise(window);
    } else if (type == net_close_window) {
        ask_to_close(window);
    }
}

// Some programs give the keys to the right window themselves.
static void give_keys(struct Window* window) {
    const struct Property* hints = property_find(window, ATOM_WM_HINTS);

    if (!(read_value(hints, 0) & 1) || read_value(hints, 1) != 0) {
        input_focus_toplevel(window, true);
    }
    if (has_protocol(window, wm_take_focus)) {
        send_protocol(window, wm_take_focus);
    }
}

void manager_take_events() {
    struct PixelEvent event;

    while (pixels_next_event(&event)) {
        struct Window* window = root.bottom;

        while (window != NULL && (event.window == 0 || window->number != (int) event.window)) {
            window = window->above;
        }
        if (event.kind == PIXELS_SCREEN_CHANGED) {
            windows_use_screen();
            continue;
        }
        if (window == NULL && event.kind != PIXELS_CLICK_OUTSIDE && event.kind != PIXELS_BUTTON_UP && event.kind != PIXELS_KEY_UP) {
            continue; // it is closed already
        }
        switch (event.kind) {
            case PIXELS_RESIZED:
                window_set_size(window, bigger(event.x - 2 * window->border, 1), bigger(event.y - 2 * window->border, 1));
                break;
            case PIXELS_MOVED_WINDOW:
                window_set_place(window, event.x, event.y);
                break;
            case PIXELS_ASK_CLOSE:
                ask_to_close(window);
                break;
            case PIXELS_HAS_KEYS:
                give_keys(window);
                break;
            case PIXELS_LOST_KEYS:
                input_focus_toplevel(window, false);
                break;
            default:
                input_handle(window, event.kind, event.screen_x, event.screen_y, event.key, event.held);
                break;
        }
    }
    input_see_pointer(event.screen_x, event.screen_y);
}
