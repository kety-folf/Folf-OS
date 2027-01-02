#include "x.h"

// The tree of windows, and what of each can be seen

struct Window root;
static uint32_t version = 1; // changes with everything that could change what can be seen

// ---- Finding ----

struct Window* window_find(const struct Request* request, uint32_t id) {
    struct Window* window = (struct Window*) things_find(id, IS_WINDOW);

    if (window == NULL) {
        fail(request, BAD_WINDOW, id);
    }
    return window;
}

struct Window* window_toplevel(struct Window* window) {
    while (window != &root && window->parent != &root) {
        window = window->parent;
    }
    return window;
}

bool window_is_inside(const struct Window* window, const struct Window* outer) {
    while (window != NULL && window != outer) {
        window = window->parent;
    }
    return window != NULL;
}

bool window_is_viewable(const struct Window* window) {
    while (window != &root && window->is_mapped) {
        window = window->parent;
    }
    return window == &root;
}

void window_place(const struct Window* window, int* x, int* y) {
    *x = 0;
    *y = 0;
    for (; window != &root; window = window->parent) {
        *x += window->x + window->border;
        *y += window->y + window->border;
    }
}

struct Box window_box(const struct Window* window) {
    struct Box box = { 0, 0, window->width, window->height };

    for (; window != &root; window = window->parent) {
        bool is_toplevel = window->parent == &root;

        box = box_move(box, (is_toplevel ? 0 : window->x) + window->border, (is_toplevel ? 0 : window->y) + window->border);
    }
    return box;
}

static struct Box outer_box(const struct Window* window) {
    struct Box box = window_box(window);

    return (struct Box) { box.left - window->border, box.top - window->border, box.right + window->border, box.bottom + window->border };
}

// ---- What can be seen ----

// Cut away what is covered by other windows or outside the ones around it.
static void cut_region(const struct Window* window, struct Region* region) {
    for (; window->parent != &root; window = window->parent) {
        for (const struct Window* other = window->above; other != NULL; other = other->above) {
            if (other->is_mapped && !other->is_input_only) {
                region_remove(region, outer_box(other));
            }
        }
        region_cut(region, window_box(window->parent));
    }
}

static bool has_picture(struct Window* window) {
    return window != &root && !window->is_input_only && window_toplevel(window)->picture != NULL && window_is_viewable(window);
}

static void find_region(struct Window* window, struct Region* region, bool is_with_children) {
    region_clear(region);
    if (!has_picture(window)) {
        return;
    }
    region_add(region, window_box(window));
    cut_region(window, region);
    for (const struct Window* child = is_with_children ? NULL : window->top; child != NULL; child = child->below) {
        if (child->is_mapped && !child->is_input_only) {
            region_remove(region, outer_box(child));
        }
    }
}

const struct Region* window_seen(struct Window* window) {
    if (window->seen_version != version) {
        window->seen_version = version;
        find_region(window, &window->seen, false);
    }
    return &window->seen;
}

// ---- Drawing them ----

static void fill_region(const struct Region* region, const struct Window* window, const struct Window* owner, uint32_t color) {
    struct Window* toplevel = window_toplevel((struct Window*) window);
    struct Pixmap* picture = toplevel->picture;
    const struct Pixmap* tile = owner != NULL ? owner->background : NULL;
    struct Box place = owner != NULL ? window_box(owner) : (struct Box) { 0 };

    for (int i = 0; i < region->count; i++) {
        struct Box box = box_cut(region->boxes[i], (struct Box) { 0, 0, picture->width, picture->height });

        for (int y = box.top; y < box.bottom; y++) {
            uint32_t* row = picture->pixels + (size_t) y * picture->width;

            if (tile == NULL) {
                for (int x = box.left; x < box.right; x++) {
                    row[x] = color;
                }
                continue;
            }
            int tile_y = (y - place.top) % tile->height;
            const uint32_t* from = tile->pixels + (size_t) (tile_y < 0 ? tile_y + tile->height : tile_y) * tile->width;
            int tile_x = (box.left - place.left) % tile->width;
            tile_x = tile_x < 0 ? tile_x + tile->width : tile_x;
            for (int x = box.left; x < box.right; x++) {
                row[x] = from[tile_x];
                tile_x = tile_x + 1 == tile->width ? 0 : tile_x + 1;
            }
        }
        toplevel->damage = box_join(toplevel->damage, box);
    }
}

static void draw_background(const struct Window* window, const struct Region* region) {
    const struct Window* owner = window;

    while (owner->has_parents_background && owner->parent != &root) {
        owner = owner->parent;
    }
    if (owner->has_background) {
        fill_region(region, window, owner, owner->background_color);
    }
}

static void draw_border(struct Window* window, struct Box area) {
    struct Region region = { 0 };

    if (window->border == 0 || !has_picture(window)) {
        return;
    }
    region_add(&region, outer_box(window));
    region_remove(&region, window_box(window));
    cut_region(window, &region);
    region_cut(&region, area);
    fill_region(&region, window, NULL, window->border_color);
    region_free(&region);
}

void window_clear(struct Window* window, struct Box area) {
    struct Region region = { 0 };

    region_copy(&region, window_seen(window));
    region_cut(&region, area);
    draw_background(window, &region);
    region_free(&region);
}

static void tell_exposed(struct Window* window, struct Box area) {
    struct Region region = { 0 };
    struct Box place = window_box(window);

    region_copy(&region, window_seen(window));
    region_cut(&region, area);
    for (int i = 0; i < region.count; i++) {
        struct Box box = box_move(region.boxes[i], -place.left, -place.top);
        uint8_t event[32] = { EXPOSE };

        set32(event + 4, window->thing.id);
        set16(event + 8, box.left);
        set16(event + 10, box.top);
        set16(event + 12, box.right - box.left);
        set16(event + 14, box.bottom - box.top);
        set16(event + 16, region.count - 1 - i);
        tell_listeners(window, WANTS_EXPOSE, event);
    }
    region_free(&region);
}

void window_expose(struct Window* window, struct Box area) {
    if (!has_picture(window)) {
        return;
    }
    draw_border(window, area);
    window_clear(window, area);
    tell_exposed(window, area);
    for (struct Window* child = window->bottom; child != NULL; child = child->above) {
        if (child->is_mapped) {
            window_expose(child, area);
        }
    }
}

void windows_show() {
    for (struct Window* window = root.bottom; window != NULL; window = window->above) {
        if (window->number != 0 && !box_is_empty(window->damage)) {
            manager_show(window);
            window->damage = (struct Box) { 0 };
        }
    }
}

// ---- The tree ----

static void take_out(struct Window* window) {
    struct Window* parent = window->parent;

    *(window->above != NULL ? &window->above->below : &parent->top) = window->below;
    *(window->below != NULL ? &window->below->above : &parent->bottom) = window->above;
    window->above = NULL;
    window->below = NULL;
    version++;
}

// Put it above another one, or at the bottom if that is NULL.
static void put_in(struct Window* window, struct Window* parent, struct Window* below) {
    window->parent = parent;
    window->below = below;
    window->above = below != NULL ? below->above : parent->bottom;
    *(window->above != NULL ? &window->above->below : &parent->top) = window;
    *(below != NULL ? &below->above : &parent->bottom) = window;
    version++;
}

struct Listener* window_listener(struct Window* window, const struct Client* client) {
    struct Listener* listener = window->listeners;

    while (listener != NULL && listener->client != client) {
        listener = listener->next;
    }
    return listener;
}

int tell_listeners(struct Window* window, uint32_t mask, const uint8_t event[32]) {
    int count = 0;

    for (struct Listener* listener = window->listeners; listener != NULL; listener = listener->next) {
        if (listener->mask & mask) {
            send_event(listener->client, event);
            count++;
        }
    }
    return count;
}

// Something happened to a window: tell those who asked there, and those who asked its parent.
// The second number in such an event is the window where they asked.
static void tell_both(struct Window* window, uint8_t event[32]) {
    set32(event + 4, window->thing.id);
    tell_listeners(window, WANTS_STRUCTURE, event);
    if (window->parent != NULL) {
        set32(event + 4, window->parent->thing.id);
        tell_listeners(window->parent, WANTS_CHILDREN, event);
    }
}

static void tell_configured(struct Window* window) {
    uint8_t event[32] = { CONFIGURED };

    set32(event + 8, window->thing.id);
    set32(event + 12, window->below != NULL ? window->below->thing.id : 0);
    set16(event + 16, window->x);
    set16(event + 18, window->y);
    set16(event + 20, window->width);
    set16(event + 22, window->height);
    set16(event + 24, window->border);
    event[26] = window->is_menu;
    tell_both(window, event);
}

static void tell_visible(struct Window* window) {
    uint8_t event[32] = { VISIBILITY };

    if (!window->is_mapped || window->is_input_only) {
        return;
    }
    set32(event + 4, window->thing.id);
    tell_listeners(window, WANTS_VISIBILITY, event);
    for (struct Window* child = window->bottom; child != NULL; child = child->above) {
        tell_visible(child);
    }
}

// Make the picture as big as the window, and keep what was in it.
static bool fit_picture(struct Window* window) {
    struct Pixmap* old = window->picture;
    int width = window->width + 2 * window->border;
    int height = window->height + 2 * window->border;

    if (old != NULL && old->width == width && old->height == height) {
        return true;
    }
    struct Pixmap* picture = pixmap_new(width, height, 24);
    if (picture == NULL) {
        return false;
    }
    for (int y = 0; old != NULL && y < smaller(height, old->height); y++) {
        memcpy(picture->pixels + (size_t) y * width, old->pixels + (size_t) y * old->width, smaller(width, old->width) * sizeof(uint32_t));
    }
    pixmap_release(old);
    window->picture = picture;
    window->damage = (struct Box) { 0, 0, width, height };
    return true;
}

static void map(struct Window* window) {
    uint8_t event[32] = { MAPPED };

    if (window->is_mapped) {
        return;
    }
    if (window->parent == &root && !window->is_input_only) {
        if (!fit_picture(window)) {
            return;
        }
        if (!manager_open(window)) {
            pixmap_release(window->picture);
            window->picture = NULL;
            return;
        }
        if (!window->is_menu) {
            tell_configured(window); // now it has a place
        }
    }
    window->is_mapped = true;
    version++;
    set32(event + 8, window->thing.id);
    event[12] = window->is_menu;
    tell_both(window, event);
    if (window_is_viewable(window)) {
        tell_visible(window);
        window_expose(window, has_picture(window) ? outer_box(window) : (struct Box) { 0 });
        input_check_pointer();
    }
}

static void unmap(struct Window* window) {
    uint8_t event[32] = { UNMAPPED };

    if (!window->is_mapped) {
        return;
    }
    struct Box area = outer_box(window);
    window->is_mapped = false;
    version++;
    set32(event + 8, window->thing.id);
    tell_both(window, event);
    input_window_gone(window);
    if (window->parent == &root) {
        manager_close(window);
        pixmap_release(window->picture);
        window->picture = NULL;
        window->damage = (struct Box) { 0 };
    } else if (!window->is_input_only) {
        window_expose(window->parent, area);
    }
    input_check_pointer();
}

static void free_window(struct Window* window) {
    while (window->top != NULL) {
        free_window(window->top);
    }
    uint8_t event[32] = { DESTROYED };
    set32(event + 8, window->thing.id);
    tell_both(window, event);
    input_window_gone(window);
    selections_forget(NULL, window);
    for (struct Window* other = root.bottom; other != NULL; other = other->above) {
        other->main = other->main == window ? NULL : other->main;
    }
    take_out(window);
    things_remove(&window->thing);
    while (window->listeners != NULL) {
        struct Listener* listener = window->listeners;
        window->listeners = listener->next;
        x_free(listener);
    }
    while (window->grabs != NULL) {
        struct PassiveGrab* grab = window->grabs;
        window->grabs = grab->next;
        x_free(grab);
    }
    properties_free(window);
    pixmap_release(window->background);
    cursor_release(window->cursor);
    region_free(&window->seen);
    x_free(window);
}

void window_destroy(struct Window* window) {
    if (window == &root) {
        return;
    }
    unmap(window);
    free_window(window);
}

static void forget_client(struct Window* window, const struct Client* client) {
    for (struct Listener** place = &window->listeners; *place != NULL;) {
        struct Listener* listener = *place;

        if (listener->client == client) {
            *place = listener->next;
            x_free(listener);
        } else {
            place = &listener->next;
        }
    }
    for (struct PassiveGrab** place = &window->grabs; *place != NULL;) {
        struct PassiveGrab* grab = *place;

        if (grab->client == client) {
            *place = grab->next;
            x_free(grab);
        } else {
            place = &grab->next;
        }
    }
    for (struct Window* child = window->bottom; child != NULL; child = child->above) {
        forget_client(child, client);
    }
}

void window_forget_client(struct Client* client) {
    forget_client(&root, client);
}

void windows_start() {
    static struct Thing colormap;

    things_add(&colormap, COLORMAP_ID, IS_COLORMAP, NULL);
    things_add(&root.thing, ROOT_ID, IS_WINDOW, NULL);
    root.is_mapped = true;
    root.colormap = COLORMAP_ID;
}

// ---- Places and sizes ----

// Children can stay near another corner or the middle when their parent gets another size.
static void move_children(struct Window* window, int wider, int higher) {
    for (struct Window* child = window->bottom; child != NULL; child = child->above) {
        int gravity = child->win_gravity;

        if (gravity < 2 || gravity > 9) {
            continue; // the normal one, or it stays where it is
        }
        int column = (gravity - 1) % 3;
        int row = (gravity - 1) / 3;
        child->x += wider * column / 2;
        child->y += higher * row / 2;

        uint8_t event[32] = { GRAVITY };
        set32(event + 8, child->thing.id);
        set16(event + 12, child->x);
        set16(event + 14, child->y);
        tell_both(child, event);
    }
}

// Everything else is done by the caller.
static void change_place(struct Window* window, int x, int y, int width, int height, int border) {
    bool is_toplevel = window->parent == &root;
    bool is_resized = width != window->width || height != window->height;
    bool has_new_border = border != window->border;
    struct Box old = outer_box(window);
    struct Box old_inside = window_box(window);
    int wider = width - window->width;
    int higher = height - window->height;

    window->x = x;
    window->y = y;
    window->width = width;
    window->height = height;
    window->border = border;
    version++;
    if (window == &root) {
        tell_configured(window); // the desktop already takes care of the windows on it
        return;
    }
    if (is_resized) {
        move_children(window, wider, higher);
    }
    if (is_toplevel && window->picture != NULL && (is_resized || has_new_border)) {
        fit_picture(window);
    }
    tell_configured(window);
    if (!window->is_mapped || window->is_input_only) {
        return;
    }
    if (!is_toplevel) {
        window_expose(window->parent, box_join(old, outer_box(window)));
    } else if (is_resized || has_new_border) {
        struct Box all = outer_box(window);

        if (window->bit_gravity != 1 || has_new_border) {
            window_expose(window, all);
        } else {
            // only what is new, on the right side and at the bottom
            window_expose(window, (struct Box) { old_inside.right, all.top, all.right, all.bottom });
            window_expose(window, (struct Box) { all.left, old_inside.bottom, smaller(old_inside.right, all.right), all.bottom });
        }
    }
    input_check_pointer();
}

void window_set_size(struct Window* window, int width, int height) {
    if (width != window->width || height != window->height) {
        change_place(window, window->x, window->y, width, height, window->border);
    }
}

void window_set_place(struct Window* window, int x, int y) {
    if (x != window->x || y != window->y) {
        change_place(window, x, y, window->width, window->height, window->border);
    }
}

#define CHANGES_X 1
#define CHANGES_Y 2
#define CHANGES_WIDTH 4
#define CHANGES_HEIGHT 8
#define CHANGES_BORDER 16
#define CHANGES_SIBLING 32
#define CHANGES_ORDER 64

static void restack(struct Window* window, struct Window* sibling, int mode) {
    struct Window* parent = window->parent;
    struct Window* below;

    switch (mode) {
        case 0: // above it, or above all
        case 2: // the same, if something covers it
        case 4:
            below = sibling != NULL ? sibling : parent->top;
            break;
        default: // below it, or below all
            below = sibling != NULL ? sibling->below : NULL;
            break;
    }
    if (below == window) {
        below = window->below;
    }
    if (below == window->below) {
        return;
    }
    take_out(window);
    put_in(window, parent, below);
    if (parent != &root && window->is_mapped && !window->is_input_only) {
        window_expose(parent, outer_box(window));
    }
}

void request_configure(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));
    uint32_t mask = get16(request->data + 8);
    const uint8_t* value = request->data + 12;
    int32_t values[7] = { 0 };

    if (window == NULL || window == &root) {
        return;
    }
    for (int i = 0; i < 7; i++) {
        if (mask & 1u << i) {
            if (value + 4 > request->data + request->size) {
                fail(request, BAD_LENGTH, 0);
                return;
            }
            values[i] = get32(value);
            value += 4;
        }
    }
    int x = mask & CHANGES_X ? (int16_t) values[0] : window->x;
    int y = mask & CHANGES_Y ? (int16_t) values[1] : window->y;
    int width = mask & CHANGES_WIDTH ? values[2] & 0xFFFF : window->width;
    int height = mask & CHANGES_HEIGHT ? values[3] & 0xFFFF : window->height;
    int border = mask & CHANGES_BORDER ? values[4] & 0xFF : window->border;
    if (width == 0 || height == 0) {
        fail(request, BAD_VALUE, 0);
        return;
    }

    struct Window* sibling = NULL;
    if (mask & CHANGES_SIBLING) {
        sibling = window_find(request, values[5]);
        if (sibling == NULL) {
            return;
        }
        if (sibling->parent != window->parent || sibling == window || !(mask & CHANGES_ORDER)) {
            fail(request, BAD_MATCH, 0);
            return;
        }
    }
    bool is_moved = x != window->x || y != window->y;
    bool is_resized = width != window->width || height != window->height || border != window->border;
    if (mask & CHANGES_ORDER) {
        restack(window, sibling, values[6]);
        if (window->parent == &root && values[6] == 0) {
            manager_raise(window);
        }
    }
    if (is_moved || is_resized) {
        change_place(window, x, y, width, height, border);
        if (window->parent == &root) {
            manager_configure(window, is_moved, is_resized);
        }
    } else if (window->parent == &root && !window->is_menu) {
        tell_configured(window); // some programs wait for an answer
    }
}

void request_circulate(const struct Request* request) {
    struct Window* parent = window_find(request, get32(request->data + 4));

    if (parent != NULL && parent->top != parent->bottom) {
        struct Window* window = request->detail == 0 ? parent->bottom : parent->top;
        uint8_t event[32] = { CIRCULATED };

        restack(window, NULL, request->detail == 0 ? 0 : 1);
        set32(event + 8, window->thing.id);
        event[16] = request->detail;
        tell_both(window, event);
    }
}

// ---- Making and changing ----

#define NUM_ATTRIBUTES 15

static bool set_listener(const struct Request* request, struct Window* window, uint32_t mask) {
    const uint32_t only_one = WANTS_REDIRECT | WANTS_REDIRECT_SIZE | WANTS_BUTTON_PRESS;
    struct Listener* own = window_listener(window, request->client);

    for (struct Listener* other = window->listeners; other != NULL; other = other->next) {
        if (other != own && other->mask & mask & only_one) {
            fail(request, BAD_ACCESS, 0);
            return false;
        }
    }
    if (window == &root && mask & WANTS_REDIRECT) {
        fail(request, BAD_ACCESS, 0); // Folf-OS is the window manager
        return false;
    }
    if (own == NULL) {
        own = x_need(sizeof(*own));
        own->client = request->client;
        own->next = window->listeners;
        window->listeners = own;
    }
    own->mask = mask;
    return true;
}

static bool set_attribute(const struct Request* request, struct Window* window, int number, uint32_t value) {
    switch (number) {
        case 0:
            if (value > 1) {
                struct Pixmap* pixmap = (struct Pixmap*) things_find(value, IS_PIXMAP);

                if (pixmap == NULL) {
                    fail(request, BAD_PIXMAP, value);
                    return false;
                }
                pixmap->users++;
                pixmap_release(window->background);
                window->background = pixmap;
            } else {
                pixmap_release(window->background);
                window->background = NULL;
            }
            window->has_parents_background = value == 1;
            window->has_background = value > 1;
            return true;
        case 1:
            pixmap_release(window->background);
            window->background = NULL;
            window->background_color = value;
            window->has_background = true;
            window->has_parents_background = false;
            return true;
        case 2:
            if (value != 0) {
                const struct Pixmap* pixmap = (struct Pixmap*) things_find(value, IS_PIXMAP);

                if (pixmap == NULL) {
                    fail(request, BAD_PIXMAP, value);
                    return false;
                }
                window->border_color = pixmap->pixels[0]; // nobody sees the difference
            }
            return true;
        case 3:
            window->border_color = value;
            return true;
        case 4:
            window->bit_gravity = value;
            return true;
        case 5:
            window->win_gravity = value;
            return true;
        case 6:
            window->backing = value;
            return true;
        case 7:
            window->backing_planes = value;
            return true;
        case 8:
            window->backing_pixel = value;
            return true;
        case 9:
            window->is_menu = value;
            return true;
        case 10:
            window->saves_under = value;
            return true;
        case 11:
            return set_listener(request, window, value);
        case 12:
            window->no_propagate = value;
            return true;
        case 13:
            window->colormap = value == 0 ? window->parent != NULL ? window->parent->colormap : COLORMAP_ID : value;
            return true;
        default: {
            struct Cursor* cursor = value == 0 ? NULL : (struct Cursor*) things_find(value, IS_CURSOR);

            if (value != 0 && cursor == NULL) {
                fail(request, BAD_CURSOR, value);
                return false;
            }
            if (cursor != NULL) {
                cursor->users++;
            }
            cursor_release(window->cursor);
            window->cursor = cursor;
            return true;
        }
    }
}

static bool set_attributes(const struct Request* request, struct Window* window, uint32_t mask, const uint8_t* value) {
    for (int i = 0; i < NUM_ATTRIBUTES; i++) {
        if (!(mask & 1u << i)) {
            continue;
        }
        if (value + 4 > request->data + request->size) {
            fail(request, BAD_LENGTH, 0);
            return false;
        }
        if (!set_attribute(request, window, i, get32(value))) {
            return false;
        }
        value += 4;
    }
    return true;
}

void request_create_window(const struct Request* request) {
    const uint8_t* data = request->data;
    uint32_t id = get32(data + 4);
    struct Window* parent = window_find(request, get32(data + 8));
    int width = get16(data + 16);
    int height = get16(data + 18);
    int kind = get16(data + 22);

    if (parent == NULL || !clients_can_add(request, id)) {
        return;
    }
    if (width == 0 || height == 0 || kind > 2) {
        fail(request, BAD_VALUE, 0);
        return;
    }
    kind = kind == 0 ? parent->is_input_only ? 2 : 1 : kind;
    if (request->detail != 0 && request->detail != 24 && kind == 1) {
        fail(request, BAD_MATCH, 0);
        return;
    }
    struct Window* window = x_need(sizeof(*window));
    things_add(&window->thing, id, IS_WINDOW, request->client);
    window->x = (int16_t) get16(data + 12);
    window->y = (int16_t) get16(data + 14);
    window->width = width;
    window->height = height;
    window->border = kind == 2 ? 0 : get16(data + 20);
    window->is_input_only = kind == 2;
    window->win_gravity = 1;
    window->backing_planes = UINT32_MAX;
    window->colormap = parent->colormap;
    put_in(window, parent, parent->top);
    if (!set_attributes(request, window, get32(data + 28), data + 32)) {
        free_window(window);
        return;
    }
    uint8_t event[32] = { CREATED };
    set32(event + 4, parent->thing.id);
    set32(event + 8, id);
    memcpy(event + 12, data + 12, 10);
    event[22] = window->is_menu;
    tell_listeners(parent, WANTS_CHILDREN, event);
}

void request_change_window(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window != NULL) {
        uint32_t mask = get32(request->data + 8);

        set_attributes(request, window, mask, request->data + 12);
        if (mask & 0xC && has_picture(window)) {
            draw_border(window, outer_box(window));
        }
        if (mask & 1u << 14) {
            input_check_pointer();
        }
    }
}

void request_get_window(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window == NULL) {
        return;
    }
    uint32_t all = 0;
    for (const struct Listener* listener = window->listeners; listener != NULL; listener = listener->next) {
        all |= listener->mask;
    }
    const struct Listener* own = window_listener(window, request->client);
    uint8_t* data = answer(request, window->backing, 12);

    set32(data + 8, VISUAL_ID);
    set16(data + 12, window->is_input_only ? 2 : 1);
    data[14] = window->bit_gravity;
    data[15] = window->win_gravity;
    set32(data + 16, window->backing_planes);
    set32(data + 20, window->backing_pixel);
    data[24] = window->saves_under;
    data[25] = 1; // its colors are always there
    data[26] = !window->is_mapped ? 0 : window_is_viewable(window) ? 2 : 1;
    data[27] = window->is_menu;
    set32(data + 28, window->colormap);
    set32(data + 32, all);
    set32(data + 36, own != NULL ? own->mask : 0);
    set16(data + 40, window->no_propagate);
}

void request_destroy_window(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window == NULL) {
        return;
    }
    if (request->code == 4) {
        window_destroy(window);
        return;
    }
    while (window != &root && window->bottom != NULL) {
        window_destroy(window->bottom);
    }
}

void request_map(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window == NULL) {
        return;
    }
    if (request->code == 8) {
        map(window);
        return;
    }
    for (struct Window* child = window->top; child != NULL; child = child->below) {
        map(child);
    }
}

void request_unmap(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window == NULL || (request->code == 10 && window == &root)) {
        return;
    }
    if (request->code == 10) {
        unmap(window);
        return;
    }
    for (struct Window* child = window->bottom; child != NULL; child = child->above) {
        unmap(child);
    }
}

void request_reparent(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));
    struct Window* parent = window_find(request, get32(request->data + 8));
    uint8_t event[32] = { REPARENTED };

    if (window == NULL || parent == NULL) {
        return;
    }
    if (window == &root || window_is_inside(parent, window)) {
        fail(request, BAD_MATCH, 0);
        return;
    }
    bool was_mapped = window->is_mapped;
    struct Window* old = window->parent;
    unmap(window);
    take_out(window);
    window->x = (int16_t) get16(request->data + 12);
    window->y = (int16_t) get16(request->data + 14);
    put_in(window, parent, parent->top);
    set32(event + 8, window->thing.id);
    set32(event + 12, parent->thing.id);
    set16(event + 16, window->x);
    set16(event + 18, window->y);
    event[20] = window->is_menu;
    tell_both(window, event);
    if (old != parent) {
        set32(event + 4, old->thing.id);
        tell_listeners(old, WANTS_CHILDREN, event);
    }
    if (was_mapped) {
        map(window);
    }
}

// ---- Questions ----

void request_get_geometry(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    const struct Window* window = (struct Window*) things_find(id, IS_WINDOW);
    const struct Pixmap* pixmap = (struct Pixmap*) things_find(id, IS_PIXMAP);

    if (window == NULL && pixmap == NULL) {
        fail(request, BAD_DRAWABLE, id);
        return;
    }
    uint8_t* data = answer(request, pixmap != NULL ? pixmap->depth : window->is_input_only ? 0 : 24, 0);
    set32(data + 8, ROOT_ID);
    set16(data + 16, pixmap != NULL ? pixmap->width : window->width);
    set16(data + 18, pixmap != NULL ? pixmap->height : window->height);
    if (window != NULL) {
        set16(data + 12, window->x);
        set16(data + 14, window->y);
        set16(data + 20, window->border);
    }
}

void request_query_tree(const struct Request* request) {
    const struct Window* window = window_find(request, get32(request->data + 4));
    int count = 0;

    if (window == NULL) {
        return;
    }
    for (const struct Window* child = window->bottom; child != NULL; child = child->above) {
        count++;
    }
    uint8_t* data = answer(request, 0, count * 4);
    set32(data + 8, ROOT_ID);
    set32(data + 12, window->parent != NULL ? window->parent->thing.id : 0);
    set16(data + 16, count);
    data += 32;
    for (const struct Window* child = window->bottom; child != NULL; child = child->above) {
        set32(data, child->thing.id);
        data += 4;
    }
}

void request_translate(const struct Request* request) {
    const struct Window* from = window_find(request, get32(request->data + 4));
    const struct Window* to = window_find(request, get32(request->data + 8));
    int x;
    int y;
    int other_x;
    int other_y;

    if (from == NULL || to == NULL) {
        return;
    }
    window_place(from, &x, &y);
    window_place(to, &other_x, &other_y);
    x += (int16_t) get16(request->data + 12) - other_x;
    y += (int16_t) get16(request->data + 14) - other_y;

    const struct Window* child = to->top;
    while (child != NULL && !(child->is_mapped && x >= child->x && x < child->x + child->width + 2 * child->border
        && y >= child->y && y < child->y + child->height + 2 * child->border)) {
        child = child->below;
    }
    uint8_t* data = answer(request, 1, 0);
    set32(data + 8, child != NULL ? child->thing.id : 0);
    set16(data + 12, x);
    set16(data + 14, y);
}

void request_clear_area(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window == NULL || window->is_input_only || !has_picture(window)) {
        return;
    }
    int x = (int16_t) get16(request->data + 8);
    int y = (int16_t) get16(request->data + 10);
    int width = get16(request->data + 12);
    int height = get16(request->data + 14);
    struct Box place = window_box(window);
    struct Box area = { x, y, width == 0 ? window->width : x + width, height == 0 ? window->height : y + height };

    area = box_cut(box_move(area, place.left, place.top), place);
    window_clear(window, area);
    if (request->detail != 0) {
        tell_exposed(window, area);
    }
}
