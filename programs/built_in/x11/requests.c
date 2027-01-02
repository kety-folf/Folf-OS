#include "x.h"

// Hello, the list of all requests, and the small ones

#define BIG_CODE 129 // the extension BIG-REQUESTS
#define MOST_BIG (4 * 1024 * 1024 - 1) // in units of 4 bytes

static const char maker[] = "Folf-OS";

// ---- Hello ----

void setup_write(struct Client* client) {
    static const uint8_t formats[][2] = { { 1, 1 }, { 4, 8 }, { 8, 8 }, { 16, 16 }, { 24, 32 }, { 32, 32 } }; // as in images.c
    static const uint8_t other_depths[] = { 1, 4, 8, 16, 32 };
    const uint32_t vendor_size = (sizeof(maker) - 1 + 3) / 4 * 4;
    const uint32_t size = 32 + vendor_size + sizeof(formats) / 2 * 8 + 40 + 8 + 24 + sizeof(other_depths) * 8;
    struct Request request = { .client = client };
    uint8_t* data = answer(&request, 0, size + 8 - 32); // this starts with 8 bytes, not 32

    data[0] = 1;
    set16(data + 2, 11); // the version
    set16(data + 4, 0);
    set16(data + 6, size / 4);
    data += 8;
    set32(data, 12101004);
    set32(data + 4, client->base);
    set32(data + 8, (1u << CLIENT_BITS) - 1);
    set16(data + 16, sizeof(maker) - 1);
    set16(data + 18, UINT16_MAX);
    data[20] = 1; // screens
    data[21] = sizeof(formats) / 2;
    data[24] = 32; // rows of bits
    data[25] = 32;
    data[26] = 8; // the numbers of keys
    data[27] = 255;
    data += 32;
    memcpy(data, maker, sizeof(maker) - 1);
    data += vendor_size;
    for (size_t i = 0; i < sizeof(formats) / 2; i++) {
        data[0] = formats[i][0];
        data[1] = formats[i][1];
        data[2] = 32;
        data += 8;
    }

    // the screen
    set32(data, ROOT_ID);
    set32(data + 4, COLORMAP_ID);
    set32(data + 8, 0xFFFFFF);
    set16(data + 20, root.width);
    set16(data + 22, root.height);
    set16(data + 24, root.width * 254 / 960); // in mm, for 96 pixels in an inch
    set16(data + 26, root.height * 254 / 960);
    set16(data + 28, 1);
    set16(data + 30, 1);
    set32(data + 32, VISUAL_ID);
    data[38] = 24;
    data[39] = 1 + sizeof(other_depths);
    data += 40;
    data[0] = 24;
    set16(data + 2, 1);
    data += 8;
    set32(data, VISUAL_ID);
    data[4] = 4; // true colors
    data[5] = 8;
    set16(data + 6, 256);
    set32(data + 8, 0xFF0000);
    set32(data + 12, 0xFF00);
    set32(data + 16, 0xFF);
    data += 24;
    for (size_t i = 0; i < sizeof(other_depths); i++) {
        data[0] = other_depths[i];
        data += 8;
    }
}

// ---- Small requests ----

static void request_nothing(const struct Request* request) {
    (void) request;
}

static void request_query_extension(const struct Request* request) {
    uint32_t length = get16(request->data + 4);
    const char* name = (const char*) request->data + 8;
    uint8_t code = 0;

    if (8 + length > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    code = length == 6 && memcmp(name, "RENDER", 6) == 0 ? RENDER_CODE : length == 12 && memcmp(name, "BIG-REQUESTS", 12) == 0 ? BIG_CODE : 0;
    uint8_t* data = answer(request, 0, 0);
    data[8] = code != 0;
    data[9] = code;
    data[11] = code == RENDER_CODE ? BAD_PICT_FORMAT : 0;
}

static void request_list_extensions(const struct Request* request) {
    static const char names[] = "\014BIG-REQUESTS\006RENDER";

    memcpy(answer(request, 2, sizeof(names) - 1) + 32, names, sizeof(names) - 1);
}

static void request_big(const struct Request* request) {
    set32(answer(request, 0, 0) + 8, MOST_BIG);
}

static void request_get_font_path(const struct Request* request) {
    answer(request, 0, 0);
}

static void request_list_colormaps(const struct Request* request) {
    uint8_t* data = answer(request, 0, 4);

    set16(data + 8, 1);
    set32(data + 32, COLORMAP_ID);
}

// Only screens with few colors have cells that programs can change.
static void request_color_cells(const struct Request* request) {
    fail(request, request->code == 86 || request->code == 87 ? BAD_ALLOC : BAD_ACCESS, 0);
}

static void request_best_size(const struct Request* request) {
    uint8_t* data = answer(request, 0, 0);

    set16(data + 8, get16(request->data + 8));
    set16(data + 10, get16(request->data + 10));
}

static void request_keyboard_control(const struct Request* request) {
    uint8_t* data = answer(request, 1, 20);

    data[12] = 0;
    data[13] = 50; // the bell
    set16(data + 14, 400);
    set16(data + 16, 100);
    memset(data + 20, 0xFF, 32); // all keys repeat
}

static void request_pointer_control(const struct Request* request) {
    uint8_t* data = answer(request, 0, 0);

    set16(data + 8, 1);
    set16(data + 10, 1);
    set16(data + 12, 4);
}

static void request_screen_saver(const struct Request* request) {
    answer(request, 0, 0);
}

static void request_list_hosts(const struct Request* request) {
    answer(request, 1, 0);
}

static void request_set_mapping(const struct Request* request) {
    answer(request, 1, 0); // no: keys and buttons are set in Folf-OS
}

static void request_kill(const struct Request* request) {
    uint32_t id = get32(request->data + 4);

    for (int i = 0; i < MOST_CLIENTS; i++) {
        if (clients[i].is_used && id != 0 && clients[i].base >> CLIENT_BITS == id >> CLIENT_BITS) {
            clients[i].is_ending = true;
            return;
        }
    }
    if (id != 0) {
        fail(request, BAD_VALUE, id);
    }
}

// ---- All of them ----

static const struct {
    void (*run)(const struct Request*);
    uint8_t size; // the least
} requests[120] = {
    [1] = { request_create_window, 32 },
    [2] = { request_change_window, 12 },
    [3] = { request_get_window, 8 },
    [4] = { request_destroy_window, 8 },
    [5] = { request_destroy_window, 8 },
    [6] = { request_nothing, 8 },
    [7] = { request_reparent, 16 },
    [8] = { request_map, 8 },
    [9] = { request_map, 8 },
    [10] = { request_unmap, 8 },
    [11] = { request_unmap, 8 },
    [12] = { request_configure, 12 },
    [13] = { request_circulate, 8 },
    [14] = { request_get_geometry, 8 },
    [15] = { request_query_tree, 8 },
    [16] = { request_intern_atom, 8 },
    [17] = { request_get_atom_name, 8 },
    [18] = { request_change_property, 24 },
    [19] = { request_delete_property, 12 },
    [20] = { request_get_property, 24 },
    [21] = { request_list_properties, 8 },
    [22] = { request_set_selection, 16 },
    [23] = { request_get_selection, 8 },
    [24] = { request_convert_selection, 24 },
    [25] = { request_send_event, 44 },
    [26] = { request_grab_pointer, 24 },
    [27] = { request_ungrab_pointer, 8 },
    [28] = { request_grab_button, 24 },
    [29] = { request_ungrab_button, 12 },
    [30] = { request_change_grab, 16 },
    [31] = { request_grab_keyboard, 16 },
    [32] = { request_ungrab_keyboard, 8 },
    [33] = { request_grab_button, 16 },
    [34] = { request_ungrab_button, 12 },
    [35] = { request_nothing, 8 }, // nothing ever waits for this
    [36] = { request_nothing, 4 }, // requests never run at the same time
    [37] = { request_nothing, 4 },
    [38] = { request_query_pointer, 8 },
    [39] = { request_motion_events, 16 },
    [40] = { request_translate, 16 },
    [41] = { request_nothing, 24 }, // only people move the mouse
    [42] = { request_set_focus, 12 },
    [43] = { request_get_focus, 4 },
    [44] = { request_query_keymap, 4 },
    [45] = { request_open_font, 12 },
    [46] = { request_close_font, 8 },
    [47] = { request_query_font, 8 },
    [48] = { request_text_size, 8 },
    [49] = { request_list_fonts, 8 },
    [50] = { request_list_fonts, 8 },
    [51] = { request_nothing, 8 },
    [52] = { request_get_font_path, 4 },
    [53] = { request_create_pixmap, 16 },
    [54] = { request_free_pixmap, 8 },
    [55] = { request_create_gc, 16 },
    [56] = { request_change_gc, 12 },
    [57] = { request_copy_gc, 16 },
    [58] = { request_set_dashes, 12 },
    [59] = { request_set_clip, 12 },
    [60] = { request_free_gc, 8 },
    [61] = { request_clear_area, 16 },
    [62] = { request_copy_area, 28 },
    [63] = { request_copy_plane, 32 },
    [64] = { request_poly_point, 12 },
    [65] = { request_poly_line, 12 },
    [66] = { request_poly_segment, 12 },
    [67] = { request_poly_rectangle, 12 },
    [68] = { request_poly_arc, 12 },
    [69] = { request_fill_poly, 16 },
    [70] = { request_fill_rectangles, 12 },
    [71] = { request_fill_arcs, 12 },
    [72] = { request_put_image, 24 },
    [73] = { request_get_image, 20 },
    [74] = { request_poly_text, 16 },
    [75] = { request_poly_text, 16 },
    [76] = { request_image_text, 16 },
    [77] = { request_image_text, 16 },
    [78] = { request_create_colormap, 16 },
    [79] = { request_free_colormap, 8 },
    [80] = { request_create_colormap, 12 },
    [81] = { request_nothing, 8 },
    [82] = { request_nothing, 8 },
    [83] = { request_list_colormaps, 8 },
    [84] = { request_alloc_color, 16 },
    [85] = { request_alloc_named, 12 },
    [86] = { request_color_cells, 12 },
    [87] = { request_color_cells, 16 },
    [88] = { request_nothing, 12 },
    [89] = { request_color_cells, 8 },
    [90] = { request_color_cells, 16 },
    [91] = { request_query_colors, 8 },
    [92] = { request_lookup_color, 12 },
    [93] = { request_create_cursor, 32 },
    [94] = { request_create_glyph_cursor, 32 },
    [95] = { request_free_cursor, 8 },
    [96] = { request_nothing, 20 },
    [97] = { request_best_size, 12 },
    [98] = { request_query_extension, 8 },
    [99] = { request_list_extensions, 4 },
    [100] = { request_nothing, 8 },
    [101] = { request_keyboard_mapping, 8 },
    [102] = { request_nothing, 8 },
    [103] = { request_keyboard_control, 4 },
    [104] = { request_nothing, 4 }, // the bell
    [105] = { request_nothing, 12 },
    [106] = { request_pointer_control, 4 },
    [107] = { request_nothing, 12 },
    [108] = { request_screen_saver, 4 },
    [109] = { request_nothing, 8 },
    [110] = { request_list_hosts, 4 },
    [111] = { request_nothing, 4 },
    [112] = { request_nothing, 4 },
    [113] = { request_kill, 8 },
    [114] = { request_rotate_properties, 12 },
    [115] = { request_nothing, 4 },
    [116] = { request_set_mapping, 4 },
    [117] = { request_pointer_mapping, 4 },
    [118] = { request_set_mapping, 4 },
    [119] = { request_modifier_mapping, 4 },
};

void requests_run(struct Client* client, uint8_t* data, uint32_t size) {
    if (get16(data + 2) == 0) {
        // the size of a big one is in between, and the rest is the same
        memcpy(data + 4, data, 4);
        data += 4;
        size -= 4;
    }
    struct Request request = { client, data, size, data[0], data[1] };

    if (request.code == 127) {
        return;
    }
    if (request.code == BIG_CODE) {
        request_big(&request);
    } else if (request.code == RENDER_CODE) {
        request_render(&request);
    } else if (request.code >= 120 || requests[request.code].run == NULL) {
        fail(&request, BAD_REQUEST, 0);
    } else if (size < requests[request.code].size) {
        fail(&request, BAD_LENGTH, 0);
    } else {
        requests[request.code].run(&request);
    }
}
