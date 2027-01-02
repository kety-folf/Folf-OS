#include "x.h"

// How and where to draw ("graphics contexts"), and the requests that draw shapes

// ---- Where ----

struct Pixmap* pixmap_new(int width, int height, int depth) {
    struct Pixmap* pixmap = x_alloc(sizeof(*pixmap));

    if (pixmap == NULL) {
        return NULL;
    }
    pixmap->pixels = x_alloc((size_t) width * height * sizeof(uint32_t));
    if (pixmap->pixels == NULL) {
        x_free(pixmap);
        return NULL;
    }
    pixmap->users = 1;
    pixmap->width = width;
    pixmap->height = height;
    pixmap->depth = depth;
    return pixmap;
}

void pixmap_release(struct Pixmap* pixmap) {
    if (pixmap != NULL && --pixmap->users == 0) {
        x_free(pixmap->pixels);
        x_free(pixmap);
    }
}

bool target_find(const struct Request* request, uint32_t id, bool is_over_children, struct Target* target) {
    struct Window* window = (struct Window*) things_find(id, IS_WINDOW);
    struct Pixmap* pixmap = (struct Pixmap*) things_find(id, IS_PIXMAP);

    *target = (struct Target) { 0 };
    if (pixmap != NULL) {
        *target = (struct Target) { .picture = pixmap, .width = pixmap->width, .height = pixmap->height, .depth = pixmap->depth };
        region_add(&target->region, (struct Box) { 0, 0, pixmap->width, pixmap->height });
        return true;
    }
    if (window == NULL || window->is_input_only) {
        fail(request, window == NULL ? BAD_DRAWABLE : BAD_MATCH, id);
        return false;
    }
    target->width = window->width;
    target->height = window->height;
    target->depth = 24;
    if (window == &root) {
        return true; // nobody can draw on the desktop
    }
    struct Box box = window_box(window);
    target->window = window_toplevel(window);
    target->picture = target->window->picture;
    target->x = box.left;
    target->y = box.top;
    region_copy(&target->region, window_seen(window));
    if (is_over_children && window->top != NULL && target->region.count > 0) {
        // the same without the children, so this includes what siblings cover. Few programs do that.
        region_clear(&target->region);
        region_add(&target->region, box_cut(box, (struct Box) { 0, 0, target->picture->width, target->picture->height }));
        for (const struct Window* outer = window->parent; outer != &root; outer = outer->parent) {
            region_cut(&target->region, window_box(outer));
        }
    }
    if (target->picture != NULL) {
        region_cut(&target->region, (struct Box) { 0, 0, target->picture->width, target->picture->height });
    }
    return true;
}

void target_free(struct Target* target) {
    region_free(&target->region);
}

void target_damage(const struct Target* target, struct Box box) {
    if (target->window != NULL && target->picture != NULL) {
        box = box_cut(box, (struct Box) { 0, 0, target->picture->width, target->picture->height });
        target->window->damage = box_join(target->window->damage, box);
    }
}

bool drawing_start(const struct Request* request, struct Target* target, struct GC** gc) {
    if (!gc_find(request, get32(request->data + 8), gc)
        || !target_find(request, get32(request->data + 4), (*gc)->draws_over_children, target)) {
        return false;
    }
    if (target->depth != (*gc)->depth) {
        target_free(target);
        fail(request, BAD_MATCH, 0);
        return false;
    }
    if ((*gc)->has_clip) {
        region_cut_with(&target->region, &(*gc)->clip, target->x + (*gc)->clip_x, target->y + (*gc)->clip_y);
    }
    return true;
}

// ---- How ----

static uint32_t apply(uint8_t function, uint32_t from, uint32_t to) {
    switch (function) {
        case 0: return 0;
        case 1: return from & to;
        case 2: return from & ~to;
        case 3: return from;
        case 4: return ~from & to;
        case 5: return to;
        case 6: return from ^ to;
        case 7: return from | to;
        case 8: return ~from & ~to;
        case 9: return ~from ^ to;
        case 10: return ~to;
        case 11: return from | ~to;
        case 12: return ~from;
        case 13: return ~from | to;
        case 14: return ~from | ~to;
        default: return UINT32_MAX;
    }
}

static uint32_t depth_mask(int depth) {
    return depth == 32 ? UINT32_MAX : (1u << depth) - 1;
}

void draw_pixel(const struct GC* gc, uint32_t* to, uint32_t color) {
    uint32_t planes = gc->planes & depth_mask(gc->depth);

    *to = (*to & ~planes) | (apply(gc->function, color, *to) & planes);
}

static int wrap(int value, int size) {
    value %= size;
    return value < 0 ? value + size : value;
}

// Everything in this box can be seen.
static void fill(const struct Target* target, const struct GC* gc, struct Box box) {
    const struct Pixmap* picture = target->picture;
    const struct Pixmap* tile = gc->fill_style == 1 ? gc->tile : gc->fill_style >= 2 ? gc->stipple : NULL;
    uint32_t mask = depth_mask(gc->depth);
    bool is_plain = gc->function == 3 && (gc->planes & mask) == mask;

    for (int y = box.top; y < box.bottom; y++) {
        uint32_t* row = picture->pixels + (size_t) y * picture->width;

        if (tile == NULL) {
            if (is_plain) {
                for (int x = box.left; x < box.right; x++) {
                    row[x] = gc->color & mask;
                }
            } else {
                for (int x = box.left; x < box.right; x++) {
                    draw_pixel(gc, &row[x], gc->color);
                }
            }
            continue;
        }
        const uint32_t* from = tile->pixels + (size_t) wrap(y - target->y - gc->tile_y, tile->height) * tile->width;
        int place = wrap(box.left - target->x - gc->tile_x, tile->width);
        for (int x = box.left; x < box.right; x++) {
            if (gc->fill_style == 1) {
                draw_pixel(gc, &row[x], from[place]);
            } else if (from[place] & 1) {
                draw_pixel(gc, &row[x], gc->color);
            } else if (gc->fill_style == 3) {
                draw_pixel(gc, &row[x], gc->background);
            }
            place = place + 1 == tile->width ? 0 : place + 1;
        }
    }
}

void draw_box(const struct Target* target, const struct GC* gc, struct Box box) {
    for (int i = 0; i < target->region.count; i++) {
        struct Box part = box_cut(target->region.boxes[i], box);

        if (!box_is_empty(part)) {
            fill(target, gc, part);
            target_damage(target, part);
        }
    }
}

// ---- Graphics contexts ----

bool gc_find(const struct Request* request, uint32_t id, struct GC** gc) {
    *gc = (struct GC*) things_find(id, IS_GC);
    if (*gc == NULL) {
        fail(request, BAD_GC, id);
    }
    return *gc != NULL;
}

void gc_destroy(struct GC* gc) {
    things_remove(&gc->thing);
    pixmap_release(gc->tile);
    pixmap_release(gc->stipple);
    font_release(gc->font);
    region_free(&gc->clip);
    x_free(gc);
}

static bool set_pixmap(const struct Request* request, struct Pixmap** place, uint32_t id, int depth) {
    struct Pixmap* pixmap = (struct Pixmap*) things_find(id, IS_PIXMAP);

    if (pixmap == NULL || pixmap->depth != depth) {
        fail(request, pixmap == NULL ? BAD_PIXMAP : BAD_MATCH, id);
        return false;
    }
    pixmap->users++;
    pixmap_release(*place);
    *place = pixmap;
    return true;
}

#define NUM_GC_VALUES 23
#define LARGEST(value, most) if ((value) > (most)) { fail(request, BAD_VALUE, value); return false; }

static bool set_gc_value(const struct Request* request, struct GC* gc, int number, uint32_t value) {
    switch (number) {
        case 0: LARGEST(value, 15); gc->function = value; return true;
        case 1: gc->planes = value; return true;
        case 2: gc->color = value; return true;
        case 3: gc->background = value; return true;
        case 4: gc->line_width = value; return true;
        case 5: LARGEST(value, 2); gc->line_style = value; return true;
        case 6: LARGEST(value, 3); gc->cap = value; return true;
        case 7: LARGEST(value, 2); gc->join = value; return true;
        case 8: LARGEST(value, 3); gc->fill_style = value; return true;
        case 9: LARGEST(value, 1); gc->fill_rule = value; return true;
        case 10: return set_pixmap(request, &gc->tile, value, gc->depth);
        case 11: return set_pixmap(request, &gc->stipple, value, 1);
        case 12: gc->tile_x = (int16_t) value; return true;
        case 13: gc->tile_y = (int16_t) value; return true;
        case 14: {
            struct Font* font = font_find(request, value);

            if (font == NULL) {
                return false;
            }
            font->users++;
            font_release(gc->font);
            gc->font = font;
            return true;
        }
        case 15: LARGEST(value, 1); gc->draws_over_children = value; return true;
        case 16: LARGEST(value, 1); gc->wants_exposures = value; return true;
        case 17: gc->clip_x = (int16_t) value; return true;
        case 18: gc->clip_y = (int16_t) value; return true;
        case 19: {
            const struct Pixmap* mask = (struct Pixmap*) things_find(value, IS_PIXMAP);

            gc->has_clip = value != 0;
            if (value == 0) {
                return true;
            }
            if (mask == NULL || mask->depth != 1) {
                fail(request, mask == NULL ? BAD_PIXMAP : BAD_MATCH, value);
                return false;
            }
            region_from_mask(&gc->clip, mask);
            return true;
        }
        case 20: gc->dash_offset = value; return true;
        case 21:
            if (value == 0 || value > 255) {
                fail(request, BAD_VALUE, value);
                return false;
            }
            gc->dash_count = 1;
            gc->dashes[0] = value;
            return true;
        default: LARGEST(value, 1); gc->arc_mode = value; return true;
    }
}

static bool set_gc_values(const struct Request* request, struct GC* gc, uint32_t mask, const uint8_t* value) {
    for (int i = 0; i < NUM_GC_VALUES; i++) {
        if (!(mask & 1u << i)) {
            continue;
        }
        if (value + 4 > request->data + request->size) {
            fail(request, BAD_LENGTH, 0);
            return false;
        }
        if (!set_gc_value(request, gc, i, get32(value))) {
            return false;
        }
        value += 4;
    }
    // without a picture to fill with, it fills with a color
    gc->fill_style = (gc->fill_style == 1 && gc->tile == NULL) || (gc->fill_style >= 2 && gc->stipple == NULL) ? 0 : gc->fill_style;
    return true;
}

void request_create_gc(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    uint32_t drawable = get32(request->data + 8);
    const struct Pixmap* pixmap = (struct Pixmap*) things_find(drawable, IS_PIXMAP);

    if (pixmap == NULL && things_find(drawable, IS_WINDOW) == NULL) {
        fail(request, BAD_DRAWABLE, drawable);
        return;
    }
    if (!clients_can_add(request, id)) {
        return;
    }
    struct GC* gc = x_need(sizeof(*gc));
    gc->depth = pixmap != NULL ? pixmap->depth : 24;
    gc->function = 3;
    gc->planes = UINT32_MAX;
    gc->background = 1;
    gc->cap = 1;
    gc->arc_mode = 1;
    gc->wants_exposures = true;
    gc->dash_count = 1;
    gc->dashes[0] = 4;
    gc->font = font_normal();
    gc->font->users++;
    things_add(&gc->thing, id, IS_GC, request->client);
    if (!set_gc_values(request, gc, get32(request->data + 12), request->data + 16)) {
        gc_destroy(gc);
    }
}

void request_change_gc(const struct Request* request) {
    struct GC* gc;

    if (gc_find(request, get32(request->data + 4), &gc)) {
        set_gc_values(request, gc, get32(request->data + 8), request->data + 12);
    }
}

void request_copy_gc(const struct Request* request) {
    struct GC* from;
    struct GC* to;
    uint32_t mask = get32(request->data + 12);

    if (!gc_find(request, get32(request->data + 4), &from) || !gc_find(request, get32(request->data + 8), &to) || from == to) {
        return;
    }
    if (from->depth != to->depth) {
        fail(request, BAD_MATCH, 0);
        return;
    }
#define COPY(number, field) if (mask & 1u << (number)) { to->field = from->field; }
    COPY(0, function) COPY(1, planes) COPY(2, color) COPY(3, background) COPY(4, line_width) COPY(5, line_style) COPY(6, cap)
    COPY(7, join) COPY(8, fill_style) COPY(9, fill_rule) COPY(12, tile_x) COPY(13, tile_y) COPY(15, draws_over_children)
    COPY(16, wants_exposures) COPY(17, clip_x) COPY(18, clip_y) COPY(20, dash_offset) COPY(22, arc_mode)
    if (mask & 1u << 10 && from->tile != NULL) {
        from->tile->users++;
        pixmap_release(to->tile);
        to->tile = from->tile;
    }
    if (mask & 1u << 11 && from->stipple != NULL) {
        from->stipple->users++;
        pixmap_release(to->stipple);
        to->stipple = from->stipple;
    }
    if (mask & 1u << 14) {
        from->font->users++;
        font_release(to->font);
        to->font = from->font;
    }
    if (mask & 1u << 19) {
        to->has_clip = from->has_clip;
        region_copy(&to->clip, &from->clip);
    }
    if (mask & 1u << 21) {
        to->dash_count = from->dash_count;
        memcpy(to->dashes, from->dashes, sizeof(to->dashes));
    }
    set_gc_values(request, to, 0, NULL);
}

void request_set_dashes(const struct Request* request) {
    struct GC* gc;
    uint32_t count = get16(request->data + 10);

    if (!gc_find(request, get32(request->data + 4), &gc)) {
        return;
    }
    if (12 + count > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    count = count > sizeof(gc->dashes) ? sizeof(gc->dashes) : count;
    for (uint32_t i = 0; i < count; i++) {
        if (request->data[12 + i] == 0) {
            count = 0;
        }
    }
    if (count == 0) {
        fail(request, BAD_VALUE, 0);
        return;
    }
    gc->dash_offset = get16(request->data + 8);
    gc->dash_count = count;
    memcpy(gc->dashes, request->data + 12, count);
}

void request_set_clip(const struct Request* request) {
    struct GC* gc;

    if (!gc_find(request, get32(request->data + 4), &gc)) {
        return;
    }
    gc->clip_x = (int16_t) get16(request->data + 8);
    gc->clip_y = (int16_t) get16(request->data + 10);
    gc->has_clip = true;
    region_clear(&gc->clip);
    for (const uint8_t* data = request->data + 12; data + 8 <= request->data + request->size; data += 8) {
        int x = (int16_t) get16(data);
        int y = (int16_t) get16(data + 2);

        region_add(&gc->clip, (struct Box) { x, y, x + get16(data + 4), y + get16(data + 6) });
    }
}

void request_free_gc(const struct Request* request) {
    struct GC* gc;

    if (gc_find(request, get32(request->data + 4), &gc)) {
        gc_destroy(gc);
    }
}

// ---- Shapes ----

// Read points: each from the start of the drawable, or from the one before. Returns how many.
static int read_spots(const struct Request* request, const struct Target* target, uint32_t start, bool is_from_last, struct Spot** spots) {
    int count = (request->size - start) / 4;
    int x = 0;
    int y = 0;

    *spots = x_need((count + 1) * sizeof(struct Spot));
    for (int i = 0; i < count; i++) {
        const uint8_t* data = request->data + start + i * 4;

        x = (is_from_last ? x : 0) + (int16_t) get16(data);
        y = (is_from_last ? y : 0) + (int16_t) get16(data + 2);
        (*spots)[i] = (struct Spot) { (target->x + x) * 256, (target->y + y) * 256 };
    }
    return count;
}

void request_poly_point(const struct Request* request) {
    struct Target target;
    struct GC* gc;
    struct Spot* spots;

    if (drawing_start(request, &target, &gc)) {
        int count = read_spots(request, &target, 12, request->detail != 0, &spots);

        for (int i = 0; i < count; i++) {
            int x = spots[i].x / 256;
            int y = spots[i].y / 256;
            draw_box(&target, gc, (struct Box) { x, y, x + 1, y + 1 });
        }
        x_free(spots);
        target_free(&target);
    }
}

void request_poly_line(const struct Request* request) {
    struct Target target;
    struct GC* gc;
    struct Spot* spots;

    if (drawing_start(request, &target, &gc)) {
        int count = read_spots(request, &target, 12, request->detail != 0, &spots);
        bool is_closed = count > 2 && spots[0].x == spots[count - 1].x && spots[0].y == spots[count - 1].y;

        draw_line(&target, gc, spots, is_closed ? count - 1 : count, is_closed);
        x_free(spots);
        target_free(&target);
    }
}

void request_poly_segment(const struct Request* request) {
    struct Target target;
    struct GC* gc;
    struct Spot* spots;

    if (drawing_start(request, &target, &gc)) {
        int count = read_spots(request, &target, 12, false, &spots);

        for (int i = 0; i + 1 < count; i += 2) {
            draw_line(&target, gc, spots + i, 2, false);
        }
        x_free(spots);
        target_free(&target);
    }
}

void request_poly_rectangle(const struct Request* request) {
    struct Target target;
    struct GC* gc;

    if (!drawing_start(request, &target, &gc)) {
        return;
    }
    for (const uint8_t* data = request->data + 12; data + 8 <= request->data + request->size; data += 8) {
        int left = (target.x + (int16_t) get16(data)) * 256;
        int top = (target.y + (int16_t) get16(data + 2)) * 256;
        int right = left + get16(data + 4) * 256;
        int bottom = top + get16(data + 6) * 256;
        struct Spot spots[] = { { left, top }, { right, top }, { right, bottom }, { left, bottom } };

        draw_line(&target, gc, spots, 4, true);
    }
    target_free(&target);
}

void request_fill_rectangles(const struct Request* request) {
    struct Target target;
    struct GC* gc;

    if (!drawing_start(request, &target, &gc)) {
        return;
    }
    for (const uint8_t* data = request->data + 12; data + 8 <= request->data + request->size; data += 8) {
        int x = target.x + (int16_t) get16(data);
        int y = target.y + (int16_t) get16(data + 2);

        draw_box(&target, gc, (struct Box) { x, y, x + get16(data + 4), y + get16(data + 6) });
    }
    target_free(&target);
}

void request_fill_poly(const struct Request* request) {
    struct Target target;
    struct GC* gc;
    struct Spot* spots;

    if (drawing_start(request, &target, &gc)) {
        int count = read_spots(request, &target, 16, request->data[13] != 0, &spots);

        shape_add(spots, count);
        shape_fill(&target, gc, gc->fill_rule == 1);
        x_free(spots);
        target_free(&target);
    }
}

static void draw_arcs(const struct Request* request, bool is_filled) {
    static struct Spot spots[MOST_ARC_SPOTS + 1];
    struct Target target;
    struct GC* gc;

    if (!drawing_start(request, &target, &gc)) {
        return;
    }
    for (const uint8_t* data = request->data + 12; data + 12 <= request->data + request->size; data += 12) {
        int x = target.x + (int16_t) get16(data);
        int y = target.y + (int16_t) get16(data + 2);
        int width = get16(data + 4);
        int height = get16(data + 6);
        int length = (int16_t) get16(data + 10);
        bool is_whole = length >= 360 * 64 || length <= -360 * 64;
        int count = arc_spots(x, y, width, height, (int16_t) get16(data + 8), length, spots);

        if (is_filled) {
            if (!is_whole && gc->arc_mode == 1) {
                spots[count++] = (struct Spot) { x * 256 + width * 128, y * 256 + height * 128 };
            }
            shape_add(spots, count);
            shape_fill(&target, gc, false);
        } else {
            draw_line(&target, gc, spots, is_whole ? count - 1 : count, is_whole);
        }
    }
    target_free(&target);
}

void request_poly_arc(const struct Request* request) {
    draw_arcs(request, false);
}

void request_fill_arcs(const struct Request* request) {
    draw_arcs(request, true);
}
