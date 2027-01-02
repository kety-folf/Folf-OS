#pragma once

#include "folf.h"

// The X11 server: lets programs for Linux have windows. See docs/x11.md for how it works, and
// "X Window System Protocol" by X.Org for what all of this means. Names and numbers here are
// the ones from there where that is possible.

// ---- memory.c ----

void* x_alloc(size_t size); // cleared. NULL if there is no more.
void* x_need(size_t size); // for small things: the server ends if there is no more
void x_free(void* memory);
void* x_resize(void* memory, size_t size); // what is new isn't cleared

// ---- Reading and writing numbers. Programs on the same computer use the same order. ----

static inline uint16_t get16(const uint8_t* data) {
    return data[0] | data[1] << 8;
}

static inline uint32_t get32(const uint8_t* data) {
    return get16(data) | (uint32_t) get16(data + 2) << 16;
}

static inline void set16(uint8_t* data, uint16_t value) {
    data[0] = value;
    data[1] = value >> 8;
}

static inline void set32(uint8_t* data, uint32_t value) {
    set16(data, value);
    set16(data + 2, value >> 16);
}

static inline int smaller(int a, int b) {
    return a < b ? a : b;
}

static inline int bigger(int a, int b) {
    return a > b ? a : b;
}

// ---- regions.c ----

struct Pixmap;

struct Box {
    int left;
    int top;
    int right; // the first one that isn't in it
    int bottom;
};

// Boxes that don't overlap
struct Region {
    struct Box* boxes;
    int count;
    int room;
};

static inline bool box_is_empty(struct Box box) {
    return box.left >= box.right || box.top >= box.bottom;
}

struct Box box_cut(struct Box a, struct Box b); // what both have
struct Box box_move(struct Box box, int x, int y);
struct Box box_join(struct Box a, struct Box b); // around both. An empty one doesn't count.

void region_clear(struct Region* region);
void region_free(struct Region* region);
void region_add(struct Region* region, struct Box box);
void region_remove(struct Region* region, struct Box box);
void region_cut(struct Region* region, struct Box box); // keep only what is in the box
void region_cut_with(struct Region* region, const struct Region* other, int x, int y); // the other one is moved by x and y
void region_copy(struct Region* to, const struct Region* from);
struct Box region_around(const struct Region* region);
void region_from_mask(struct Region* region, const struct Pixmap* mask); // where its pixels aren't 0

// ---- Things with a number (clients.c) ----

enum Kind {
    IS_WINDOW = 1,
    IS_PIXMAP,
    IS_GC,
    IS_FONT,
    IS_CURSOR,
    IS_COLORMAP,
    IS_PICTURE,
    IS_GLYPHS,
};

struct Client;

struct Thing {
    uint32_t id;
    enum Kind kind;
    struct Client* client; // NULL for the server's own
    struct Thing* next; // with the same hash
};

void things_add(struct Thing* thing, uint32_t id, enum Kind kind, struct Client* client);
void things_remove(struct Thing* thing);
struct Thing* things_find(uint32_t id, enum Kind kind); // or NULL

// ---- Requests and answers (clients.c) ----

enum Problem {
    BAD_REQUEST = 1,
    BAD_VALUE = 2,
    BAD_WINDOW = 3,
    BAD_PIXMAP = 4,
    BAD_ATOM = 5,
    BAD_CURSOR = 6,
    BAD_FONT = 7,
    BAD_MATCH = 8,
    BAD_DRAWABLE = 9,
    BAD_ACCESS = 10,
    BAD_ALLOC = 11,
    BAD_COLORMAP = 12,
    BAD_GC = 13,
    BAD_ID = 14,
    BAD_NAME = 15,
    BAD_LENGTH = 16,
    // those of extensions
    BAD_PICT_FORMAT = 128,
    BAD_PICTURE = 129,
    BAD_PICT_OP = 130,
    BAD_GLYPHSET = 131,
    BAD_GLYPH = 132,
};

struct Client {
    bool is_used;
    bool is_set_up; // it said hello
    bool is_ending;
    int file;
    uint32_t base; // of its numbers
    uint16_t sequence; // of the request that runs now
    uint8_t* in;
    uint32_t in_size;
    uint32_t in_room;
    uint8_t* out;
    uint32_t out_size;
    uint32_t out_room;
    uint32_t last_time; // when it sent something
};

#define MOST_CLIENTS 28
#define CLIENT_BITS 21 // the numbers that each one can choose
extern struct Client clients[MOST_CLIENTS];

// The request that runs now
struct Request {
    struct Client* client;
    const uint8_t* data;
    uint32_t size; // in bytes, always a multiple of 4
    uint8_t code;
    uint8_t detail; // the second byte
};

// Answer with an error, once for each request.
void fail(const struct Request* request, enum Problem problem, uint32_t value);

// Start an answer. Returns where its 32 bytes and the extra ones are, all cleared. This is only
// good until something else is sent.
uint8_t* answer(const struct Request* request, uint8_t detail, uint32_t extra);

// Send an event of 32 bytes. This adds the sequence number.
void send_event(struct Client* client, const uint8_t event[32]);

bool clients_start();
void clients_wait(); // until someone sends something, or a window has an event
void clients_read();
void clients_write();
void clients_remove_ended();
int clients_count();
bool clients_can_add(const struct Request* request, uint32_t id); // otherwise it fails

void requests_run(struct Client* client, uint8_t* data, uint32_t size); // requests.c
void setup_write(struct Client* client); // requests.c

uint32_t server_time(); // for events. Never 0.

// ---- properties.c ----

enum {
    ATOM_ATOM = 4,
    ATOM_CARDINAL = 6,
    ATOM_STRING = 31,
    ATOM_WINDOW = 33,
    ATOM_WM_HINTS = 35,
    ATOM_WM_NAME = 39,
    ATOM_WM_NORMAL_HINTS = 40,
    ATOM_WM_TRANSIENT_FOR = 68,
};

uint32_t atom_get(const char* name, uint32_t length, bool only_if_exists); // or 0
uint32_t atom_named(const char* name);
const char* atom_name(uint32_t atom, uint32_t* length); // or NULL

// ---- Pictures and windows ----

// Each pixel has 32 bits, whatever the depth is.
struct Pixmap {
    struct Thing thing;
    int users; // it goes when nobody needs it any more
    int width;
    int height;
    int depth;
    uint32_t* pixels;
};

struct Pixmap* pixmap_new(int width, int height, int depth); // or NULL
void pixmap_release(struct Pixmap* pixmap); // can be NULL

struct Listener {
    struct Listener* next;
    struct Client* client;
    uint32_t mask;
};

struct Property {
    struct Property* next;
    uint32_t name;
    uint32_t type;
    uint8_t format; // 8, 16 or 32 bits
    uint32_t size; // in bytes
    uint8_t* data;
};

struct PassiveGrab {
    struct PassiveGrab* next;
    struct Client* client;
    bool is_key;
    uint8_t detail; // 0 for any
    uint16_t held; // ANY_HELD for any
    uint16_t mask;
    bool has_owner_events;
};

#define ANY_HELD 0x8000

struct Window {
    struct Thing thing;
    struct Window* parent; // NULL for the root
    struct Window* bottom; // of its children
    struct Window* top;
    struct Window* above; // its sibling
    struct Window* below;
    int x; // in the parent, with the border
    int y;
    int width; // without it
    int height;
    int border;
    bool is_input_only;
    bool is_mapped;
    bool is_menu; // "override redirect": no window manager may touch it
    bool has_background;
    bool has_parents_background;
    struct Pixmap* background; // or NULL for the color
    uint32_t background_color;
    uint32_t border_color;
    uint8_t bit_gravity;
    uint8_t win_gravity;
    uint8_t backing;
    bool saves_under;
    uint32_t backing_planes;
    uint32_t backing_pixel;
    uint32_t colormap;
    uint32_t no_propagate;
    struct Listener* listeners;
    struct Property* properties;
    struct PassiveGrab* grabs;
    struct Cursor* cursor; // or NULL for the one of the parent

    // Only for the children of the root. All windows inside are drawn in the same picture.
    int number; // the real window, or 0
    struct Pixmap* picture;
    struct Box damage; // what has to be shown
    struct Window* main; // the window that this one is a dialog of, or NULL
    uint32_t pointer; // its shape, one for pixels.h
    uint32_t close_time; // when someone wanted to close it, or 0

    // Where it can be seen in that picture
    struct Region seen; // without its children
    uint32_t seen_version;
};

#define ROOT_ID 1
#define COLORMAP_ID 2
#define VISUAL_ID 3
extern struct Window root;

struct Window* window_find(const struct Request* request, uint32_t id); // fails if there is none
struct Window* window_toplevel(struct Window* window); // the child of the root, or the root
bool window_is_inside(const struct Window* window, const struct Window* outer); // or the same
bool window_is_viewable(const struct Window* window);
void window_place(const struct Window* window, int* x, int* y); // of its inside on the screen
struct Box window_box(const struct Window* window); // its inside, in the picture
const struct Region* window_seen(struct Window* window);
void window_forget_client(struct Client* client);
void window_destroy(struct Window* window);
void window_set_size(struct Window* window, int width, int height); // from the real one
void window_set_place(struct Window* window, int x, int y);
void window_expose(struct Window* window, struct Box area); // in its picture
void window_clear(struct Window* window, struct Box area); // the same, but without events
void windows_start();
bool windows_use_screen(); // also when it has another size
void windows_show(); // everything that was drawn
struct Listener* window_listener(struct Window* window, const struct Client* client); // or NULL

void request_create_window(const struct Request* request);
void request_change_window(const struct Request* request);
void request_get_window(const struct Request* request);
void request_destroy_window(const struct Request* request);
void request_reparent(const struct Request* request);
void request_map(const struct Request* request);
void request_unmap(const struct Request* request);
void request_configure(const struct Request* request);
void request_circulate(const struct Request* request);
void request_get_geometry(const struct Request* request);
void request_query_tree(const struct Request* request);
void request_translate(const struct Request* request);
void request_clear_area(const struct Request* request);

struct Property* property_find(const struct Window* window, uint32_t name); // or NULL
void property_set(struct Window* window, uint32_t name, uint32_t type, uint8_t format, const void* data, uint32_t size);
void properties_free(struct Window* window);
void selections_forget(const struct Client* client, const struct Window* window); // one of them

void request_intern_atom(const struct Request* request);
void request_get_atom_name(const struct Request* request);
void request_change_property(const struct Request* request);
void request_delete_property(const struct Request* request);
void request_get_property(const struct Request* request);
void request_list_properties(const struct Request* request);
void request_rotate_properties(const struct Request* request);
void request_set_selection(const struct Request* request);
void request_get_selection(const struct Request* request);
void request_convert_selection(const struct Request* request);

// ---- manager.c: the real windows ----

void manager_start();
bool manager_open(struct Window* window); // show a child of the root
void manager_close(struct Window* window);
void manager_configure(struct Window* window, bool is_moved, bool is_resized);
void manager_raise(struct Window* window);
void manager_property_changed(struct Window* window, uint32_t name);
void manager_show(struct Window* window); // its damage
void manager_take_events();
void manager_set_pointer(const struct Window* window); // the shape where the mouse is
void manager_message(struct Window* window, uint32_t type, const uint8_t* data); // from a program to the root

// ---- drawing.c ----

struct GC {
    struct Thing thing;
    int depth;
    uint8_t function;
    uint32_t planes;
    uint32_t color;
    uint32_t background;
    uint16_t line_width;
    uint8_t line_style;
    uint8_t cap;
    uint8_t join;
    uint8_t fill_style;
    uint8_t fill_rule;
    uint8_t arc_mode;
    struct Pixmap* tile;
    struct Pixmap* stipple;
    int tile_x;
    int tile_y;
    struct Font* font;
    bool draws_over_children;
    bool wants_exposures;
    int clip_x;
    int clip_y;
    bool has_clip;
    struct Region clip;
    uint16_t dash_offset;
    uint8_t dash_count;
    uint8_t dashes[32];
};

// Where to draw
struct Target {
    struct Pixmap* picture; // NULL if nothing can be seen
    struct Window* window; // the child of the root that it belongs to, or NULL
    int x; // the place of the drawable in the picture
    int y;
    int width; // of the drawable
    int height;
    int depth;
    struct Region region; // where it can be seen
};

// Find out where something is drawn. Fails if there is no such drawable.
bool target_find(const struct Request* request, uint32_t id, bool is_over_children, struct Target* target);
void target_free(struct Target* target);
void target_damage(const struct Target* target, struct Box box); // in the picture

bool gc_find(const struct Request* request, uint32_t id, struct GC** gc);
bool drawing_start(const struct Request* request, struct Target* target, struct GC** gc); // for most requests that draw
void gc_destroy(struct GC* gc);

// Draw with a GC. Places are in the picture.
void draw_box(const struct Target* target, const struct GC* gc, struct Box box);
void draw_pixel(const struct GC* gc, uint32_t* to, uint32_t color); // with its function and planes

void request_create_gc(const struct Request* request);
void request_change_gc(const struct Request* request);
void request_copy_gc(const struct Request* request);
void request_set_dashes(const struct Request* request);
void request_set_clip(const struct Request* request);
void request_free_gc(const struct Request* request);
void request_poly_point(const struct Request* request);
void request_poly_line(const struct Request* request);
void request_poly_segment(const struct Request* request);
void request_poly_rectangle(const struct Request* request);
void request_poly_arc(const struct Request* request);
void request_fill_poly(const struct Request* request);
void request_fill_rectangles(const struct Request* request);
void request_fill_arcs(const struct Request* request);

// ---- shapes.c ----

struct Spot { // in 1/256 of a pixel
    int x;
    int y;
};

// Fill a shape that has one or more parts. Parts that are pieces never cut holes in others.
void shape_add(const struct Spot* spots, int count);
void shape_add_piece(const struct Spot* spots, int count);
void shape_fill(const struct Target* target, const struct GC* gc, bool is_winding);

void draw_line(const struct Target* target, const struct GC* gc, const struct Spot* spots, int count, bool is_closed);

// The points of an arc, as in the requests. Returns how many there are.
#define MOST_ARC_SPOTS 1030
double shape_root(double value); // the square root
int arc_spots(int x, int y, int width, int height, int start, int length, struct Spot* spots);

// ---- images.c ----

void request_create_pixmap(const struct Request* request);
void request_free_pixmap(const struct Request* request);
void request_copy_area(const struct Request* request);
void request_copy_plane(const struct Request* request);
void request_put_image(const struct Request* request);
void request_get_image(const struct Request* request);
uint32_t image_row_size(int width, int depth); // in bytes

// ---- text.c ----

struct Font {
    struct Thing thing;
    int users;
    int scale; // of the letters with 8 x 16 pixels
    bool is_bold;
    bool has_symbols; // instead of letters
    bool is_for_cursors;
};

uint8_t font_letter(uint32_t character); // its place in the letters of Folf-OS
struct Font* font_find(const struct Request* request, uint32_t id);
void font_release(struct Font* font);
struct Font* font_normal();
void request_open_font(const struct Request* request);
void request_close_font(const struct Request* request);
void request_query_font(const struct Request* request);
void request_text_size(const struct Request* request);
void request_list_fonts(const struct Request* request);
void request_poly_text(const struct Request* request);
void request_image_text(const struct Request* request);

// ---- colors.c ----

bool color_find(const char* name, uint32_t length, uint32_t* color);
void request_create_colormap(const struct Request* request);
void request_free_colormap(const struct Request* request);
void request_alloc_color(const struct Request* request);
void request_alloc_named(const struct Request* request);
void request_query_colors(const struct Request* request);
void request_lookup_color(const struct Request* request);

// ---- input.c ----

struct Cursor {
    struct Thing thing;
    int users;
    uint32_t shape; // one for pixels.h
};

void cursor_release(struct Cursor* cursor);
struct Cursor* cursor_new(const struct Request* request, uint32_t id, uint32_t shape); // can fail

enum EventCode {
    KEY_PRESS = 2,
    KEY_RELEASE = 3,
    BUTTON_PRESS = 4,
    BUTTON_RELEASE = 5,
    MOTION = 6,
    ENTER = 7,
    LEAVE = 8,
    FOCUS_IN = 9,
    FOCUS_OUT = 10,
    KEYMAP = 11,
    EXPOSE = 12,
    GRAPHICS_EXPOSE = 13,
    NO_EXPOSE = 14,
    VISIBILITY = 15,
    CREATED = 16,
    DESTROYED = 17,
    UNMAPPED = 18,
    MAPPED = 19,
    REPARENTED = 21,
    CONFIGURED = 22,
    GRAVITY = 24,
    CIRCULATED = 26,
    PROPERTY_CHANGED = 28,
    SELECTION_CLEAR = 29,
    SELECTION_REQUEST = 30,
    SELECTION_NOTIFY = 31,
    CLIENT_MESSAGE = 33,
};

#define WANTS_KEY_PRESS (1u << 0)
#define WANTS_KEY_RELEASE (1u << 1)
#define WANTS_BUTTON_PRESS (1u << 2)
#define WANTS_BUTTON_RELEASE (1u << 3)
#define WANTS_ENTER (1u << 4)
#define WANTS_LEAVE (1u << 5)
#define WANTS_MOTION (1u << 6)
#define WANTS_BUTTON_MOTION (1u << 13)
#define WANTS_EXPOSE (1u << 15)
#define WANTS_VISIBILITY (1u << 16)
#define WANTS_STRUCTURE (1u << 17)
#define WANTS_REDIRECT_SIZE (1u << 18)
#define WANTS_CHILDREN (1u << 19)
#define WANTS_REDIRECT (1u << 20)
#define WANTS_FOCUS (1u << 21)
#define WANTS_PROPERTIES (1u << 22)
#define WANTS_OWNER_GRAB (1u << 24)

// Give an event to everybody who wants it from this window. Returns how many that are.
int tell_listeners(struct Window* window, uint32_t mask, const uint8_t event[32]);

void input_handle(struct Window* window, uint32_t kind, int x, int y, uint32_t key, uint32_t held); // the place is on the screen
void input_see_pointer(int x, int y);
void input_window_gone(struct Window* window); // it can't be seen any more
void input_forget_client(const struct Client* client);
void input_check_pointer(); // after windows have changed
void input_focus_toplevel(struct Window* window, bool has_keys);

void request_send_event(const struct Request* request);
void request_grab_pointer(const struct Request* request);
void request_ungrab_pointer(const struct Request* request);
void request_change_grab(const struct Request* request);
void request_grab_keyboard(const struct Request* request);
void request_ungrab_keyboard(const struct Request* request);
void request_grab_button(const struct Request* request); // or a key
void request_ungrab_button(const struct Request* request);
void request_query_pointer(const struct Request* request);
void request_motion_events(const struct Request* request);
void request_set_focus(const struct Request* request);
void request_get_focus(const struct Request* request);
void request_query_keymap(const struct Request* request);
void request_keyboard_mapping(const struct Request* request);
void request_modifier_mapping(const struct Request* request);
void request_pointer_mapping(const struct Request* request);
void request_create_cursor(const struct Request* request);
void request_create_glyph_cursor(const struct Request* request);
void request_free_cursor(const struct Request* request);

// ---- render.c: the extension RENDER ----

#define RENDER_CODE 130
void request_render(const struct Request* request);
void picture_destroy(struct Thing* thing);
void glyphs_release(struct Thing* thing);
