#include "x.h"

// Names with numbers ("atoms"), what programs write on windows, and selections: who has the
// text that was copied. Programs give it to each other through a window.

// ---- Atoms ----

static const char* const first_names[] = {
    "PRIMARY", "SECONDARY", "ARC", "ATOM", "BITMAP", "CARDINAL", "COLORMAP", "CURSOR", "CUT_BUFFER0", "CUT_BUFFER1", "CUT_BUFFER2",
    "CUT_BUFFER3", "CUT_BUFFER4", "CUT_BUFFER5", "CUT_BUFFER6", "CUT_BUFFER7", "DRAWABLE", "FONT", "INTEGER", "PIXMAP", "POINT", "RECTANGLE",
    "RESOURCE_MANAGER", "RGB_COLOR_MAP", "RGB_BEST_MAP", "RGB_BLUE_MAP", "RGB_DEFAULT_MAP", "RGB_GRAY_MAP", "RGB_GREEN_MAP", "RGB_RED_MAP",
    "STRING", "VISUALID", "WINDOW", "WM_COMMAND", "WM_HINTS", "WM_CLIENT_MACHINE", "WM_ICON_NAME", "WM_ICON_SIZE", "WM_NAME",
    "WM_NORMAL_HINTS", "WM_SIZE_HINTS", "WM_ZOOM_HINTS", "MIN_SPACE", "NORM_SPACE", "MAX_SPACE", "END_SPACE", "SUPERSCRIPT_X",
    "SUPERSCRIPT_Y", "SUBSCRIPT_X", "SUBSCRIPT_Y", "UNDERLINE_POSITION", "UNDERLINE_THICKNESS", "STRIKEOUT_ASCENT", "STRIKEOUT_DESCENT",
    "ITALIC_ANGLE", "X_HEIGHT", "QUAD_WIDTH", "WEIGHT", "POINT_SIZE", "RESOLUTION", "COPYRIGHT", "NOTICE", "FONT_NAME", "FAMILY_NAME",
    "FULL_NAME", "CAP_HEIGHT", "WM_CLASS", "WM_TRANSIENT_FOR",
};
#define NUM_FIRST (sizeof(first_names) / sizeof(first_names[0]))

struct Atom {
    struct Atom* next;
    uint32_t number;
    uint32_t length;
    char name[];
};

#define NUM_LISTS 512
#define MOST_ATOMS 65536
static struct Atom* lists[NUM_LISTS];
static struct Atom** atoms; // by number
static uint32_t num_atoms;

static void add_atom(const char* name, uint32_t length, uint32_t list) {
    struct Atom* atom = x_need(sizeof(*atom) + length + 1);

    atom->number = ++num_atoms;
    atom->length = length;
    memcpy(atom->name, name, length);
    atom->next = lists[list];
    lists[list] = atom;
    if (atoms == NULL) {
        atoms = x_need((MOST_ATOMS + 1) * sizeof(*atoms));
    }
    atoms[atom->number] = atom;
}

static uint32_t find_list(const char* name, uint32_t length) {
    uint32_t hash = 5381;

    for (uint32_t i = 0; i < length; i++) {
        hash = hash * 33 + (uint8_t) name[i];
    }
    return hash % NUM_LISTS;
}

uint32_t atom_get(const char* name, uint32_t length, bool only_if_exists) {
    if (num_atoms == 0) {
        for (size_t i = 0; i < NUM_FIRST; i++) {
            add_atom(first_names[i], strlen(first_names[i]), find_list(first_names[i], strlen(first_names[i])));
        }
    }
    uint32_t list = find_list(name, length);
    for (const struct Atom* atom = lists[list]; atom != NULL; atom = atom->next) {
        if (atom->length == length && memcmp(atom->name, name, length) == 0) {
            return atom->number;
        }
    }
    if (only_if_exists || num_atoms == MOST_ATOMS) {
        return 0;
    }
    add_atom(name, length, list);
    return num_atoms;
}

uint32_t atom_named(const char* name) {
    return atom_get(name, strlen(name), false);
}

const char* atom_name(uint32_t number, uint32_t* length) {
    if (number == 0 || number > num_atoms) {
        return NULL;
    }
    *length = atoms[number]->length;
    return atoms[number]->name;
}

static bool check_atom(const struct Request* request, uint32_t number) {
    uint32_t length;

    if (atom_name(number, &length) == NULL) {
        fail(request, BAD_ATOM, number);
        return false;
    }
    return true;
}

void request_intern_atom(const struct Request* request) {
    uint32_t length = get16(request->data + 4);

    if (8 + length > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    uint32_t atom = atom_get((const char*) request->data + 8, length, request->detail != 0);
    set32(answer(request, 0, 0) + 8, atom);
}

void request_get_atom_name(const struct Request* request) {
    uint32_t length;
    const char* name = atom_name(get32(request->data + 4), &length);

    if (name == NULL) {
        fail(request, BAD_ATOM, get32(request->data + 4));
        return;
    }
    uint8_t* data = answer(request, 0, length);
    set16(data + 8, length);
    memcpy(data + 32, name, length);
}

// ---- Properties ----

struct Property* property_find(const struct Window* window, uint32_t name) {
    struct Property* property = window->properties;

    while (property != NULL && property->name != name) {
        property = property->next;
    }
    return property;
}

static void tell_changed(struct Window* window, uint32_t name, bool is_gone) {
    uint8_t event[32] = { PROPERTY_CHANGED };

    set32(event + 4, window->thing.id);
    set32(event + 8, name);
    set32(event + 12, server_time());
    event[16] = is_gone;
    tell_listeners(window, WANTS_PROPERTIES, event);
    if (window->parent == &root) {
        manager_property_changed(window, name);
    }
}

static bool replace(struct Window* window, uint32_t name, uint32_t type, uint8_t format, const void* data, uint32_t size) {
    struct Property* property = property_find(window, name);
    uint8_t* copy = x_alloc(size);

    if (copy == NULL) {
        return false;
    }
    memcpy(copy, data, size);
    if (property == NULL) {
        property = x_need(sizeof(*property));
        property->name = name;
        property->next = window->properties;
        window->properties = property;
    }
    x_free(property->data);
    property->data = copy;
    property->type = type;
    property->format = format;
    property->size = size;
    return true;
}

void property_set(struct Window* window, uint32_t name, uint32_t type, uint8_t format, const void* data, uint32_t size) {
    replace(window, name, type, format, data, size);
    tell_changed(window, name, false);
}

static void remove_property(struct Window* window, struct Property* property) {
    uint32_t name = property->name;
    struct Property** place = &window->properties;

    while (*place != property) {
        place = &(*place)->next;
    }
    *place = property->next;
    x_free(property->data);
    x_free(property);
    tell_changed(window, name, true);
}

void properties_free(struct Window* window) {
    while (window->properties != NULL) {
        struct Property* property = window->properties;

        window->properties = property->next;
        x_free(property->data);
        x_free(property);
    }
}

void request_change_property(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));
    uint32_t name = get32(request->data + 8);
    uint32_t type = get32(request->data + 12);
    uint8_t format = request->data[16];
    uint64_t size = (uint64_t) get32(request->data + 20) * format / 8;
    const uint8_t* data = request->data + 24;

    if (window == NULL || !check_atom(request, name) || !check_atom(request, type)) {
        return;
    }
    if ((format != 8 && format != 16 && format != 32) || request->detail > 2) {
        fail(request, BAD_VALUE, format);
        return;
    }
    if (24 + size > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    const struct Property* old = property_find(window, name);
    if (request->detail == 0 || old == NULL) {
        if (!replace(window, name, type, format, data, size)) {
            fail(request, BAD_ALLOC, 0);
            return;
        }
    } else {
        // before or after what is there
        if (old->type != type || old->format != format) {
            fail(request, BAD_MATCH, 0);
            return;
        }
        uint8_t* both = x_alloc(old->size + size);
        if (both == NULL) {
            fail(request, BAD_ALLOC, 0);
            return;
        }
        uint32_t total = old->size + size;
        memcpy(both + (request->detail == 1 ? size : 0), old->data, old->size);
        memcpy(both + (request->detail == 1 ? 0 : old->size), data, size);
        bool is_done = replace(window, name, type, format, both, total);
        x_free(both);
        if (!is_done) {
            fail(request, BAD_ALLOC, 0);
            return;
        }
    }
    tell_changed(window, name, false);
}

void request_delete_property(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));

    if (window != NULL && check_atom(request, get32(request->data + 8))) {
        struct Property* property = property_find(window, get32(request->data + 8));

        if (property != NULL) {
            remove_property(window, property);
        }
    }
}

void request_get_property(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));
    uint32_t type = get32(request->data + 12);
    uint64_t start = (uint64_t) get32(request->data + 16) * 4;
    uint64_t most = (uint64_t) get32(request->data + 20) * 4;

    if (window == NULL || !check_atom(request, get32(request->data + 8)) || (type != 0 && !check_atom(request, type))) {
        return;
    }
    struct Property* property = property_find(window, get32(request->data + 8));
    if (property == NULL) {
        answer(request, 0, 0);
        return;
    }
    if (type != 0 && type != property->type) {
        uint8_t* data = answer(request, property->format, 0);
        set32(data + 8, property->type);
        set32(data + 12, property->size);
        return;
    }
    if (start > property->size) {
        fail(request, BAD_VALUE, get32(request->data + 16));
        return;
    }
    uint32_t size = property->size - start < most ? property->size - start : most;
    uint32_t left = property->size - start - size;
    uint8_t* data = answer(request, property->format, size);
    set32(data + 8, property->type);
    set32(data + 12, left);
    set32(data + 16, size / (property->format / 8));
    memcpy(data + 32, property->data + start, size);
    if (request->detail != 0 && left == 0) {
        remove_property(window, property);
    }
}

void request_list_properties(const struct Request* request) {
    const struct Window* window = window_find(request, get32(request->data + 4));
    int count = 0;

    if (window == NULL) {
        return;
    }
    for (const struct Property* property = window->properties; property != NULL; property = property->next) {
        count++;
    }
    uint8_t* data = answer(request, 0, count * 4);
    set16(data + 8, count);
    data += 32;
    for (const struct Property* property = window->properties; property != NULL; property = property->next) {
        set32(data, property->name);
        data += 4;
    }
}

void request_rotate_properties(const struct Request* request) {
    struct Window* window = window_find(request, get32(request->data + 4));
    int count = get16(request->data + 8);
    int move = (int16_t) get16(request->data + 10);

    if (window == NULL || count == 0) {
        return;
    }
    if (12 + count * 4u > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < i; j++) {
            if (get32(request->data + 12 + i * 4) == get32(request->data + 12 + j * 4)) {
                fail(request, BAD_MATCH, 0);
                return;
            }
        }
        if (property_find(window, get32(request->data + 12 + i * 4)) == NULL) {
            fail(request, BAD_MATCH, 0);
            return;
        }
    }
    struct Property** found = x_need(count * sizeof(*found));
    for (int i = 0; i < count; i++) {
        found[i] = property_find(window, get32(request->data + 12 + i * 4));
    }
    move = (move % count + count) % count;
    for (int i = 0; i < count; i++) {
        found[i]->name = get32(request->data + 12 + (i + move) % count * 4);
    }
    x_free(found);
    for (int i = 0; i < count && move != 0; i++) {
        tell_changed(window, get32(request->data + 12 + i * 4), false);
    }
}

// ---- Selections ----

struct Selection {
    struct Selection* next;
    uint32_t name;
    struct Window* window;
    struct Client* client;
    uint32_t time;
};
static struct Selection* selections;

static struct Selection* find_selection(uint32_t name) {
    struct Selection* selection = selections;

    while (selection != NULL && selection->name != name) {
        selection = selection->next;
    }
    return selection;
}

void selections_forget(const struct Client* client, const struct Window* window) {
    for (struct Selection* selection = selections; selection != NULL; selection = selection->next) {
        if (selection->window != NULL && (client == NULL || selection->client == client) && (window == NULL || selection->window == window)) {
            selection->window = NULL;
            selection->client = NULL;
        }
    }
}

void request_set_selection(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    uint32_t name = get32(request->data + 8);
    uint32_t time = get32(request->data + 12);
    struct Window* window = id == 0 ? NULL : window_find(request, id);

    if ((id != 0 && window == NULL) || !check_atom(request, name)) {
        return;
    }
    time = time == 0 ? server_time() : time;
    struct Selection* selection = find_selection(name);
    if (selection == NULL) {
        selection = x_need(sizeof(*selection));
        selection->name = name;
        selection->next = selections;
        selections = selection;
    } else if ((int32_t) (time - selection->time) < 0) {
        return;
    }
    if (selection->client != NULL && (window == NULL || selection->client != request->client)) {
        uint8_t event[32] = { SELECTION_CLEAR };

        set32(event + 4, time);
        set32(event + 8, selection->window->thing.id);
        set32(event + 12, name);
        send_event(selection->client, event);
    }
    selection->window = window;
    selection->client = window != NULL ? request->client : NULL;
    selection->time = time;
}

void request_get_selection(const struct Request* request) {
    if (check_atom(request, get32(request->data + 4))) {
        const struct Selection* selection = find_selection(get32(request->data + 4));
        uint8_t* data = answer(request, 0, 0);

        set32(data + 8, selection != NULL && selection->window != NULL ? selection->window->thing.id : 0);
    }
}

void request_convert_selection(const struct Request* request) {
    const struct Window* window = window_find(request, get32(request->data + 4));
    uint32_t name = get32(request->data + 8);
    uint8_t event[32] = { 0 };

    if (window == NULL || !check_atom(request, name) || !check_atom(request, get32(request->data + 12))) {
        return;
    }
    const struct Selection* selection = find_selection(name);
    if (selection != NULL && selection->window != NULL) {
        event[0] = SELECTION_REQUEST;
        set32(event + 4, get32(request->data + 20));
        set32(event + 8, selection->window->thing.id);
        memcpy(event + 12, request->data + 4, 16); // who asks, for what, as what, and where to put it
        send_event(selection->client, event);
        return;
    }
    event[0] = SELECTION_NOTIFY; // nobody has it
    set32(event + 4, get32(request->data + 20));
    memcpy(event + 8, request->data + 4, 12);
    send_event(request->client, event);
}
