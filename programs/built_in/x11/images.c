#include "x.h"

// Pictures, and copying between them and windows

static const struct {
    uint8_t depth;
    uint8_t bits; // for each pixel, when it is sent
} formats[] = { { 1, 1 }, { 4, 8 }, { 8, 8 }, { 16, 16 }, { 24, 32 }, { 32, 32 } };

static int find_bits(int depth) {
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        if (formats[i].depth == depth) {
            return formats[i].bits;
        }
    }
    return 0;
}

uint32_t image_row_size(int width, int depth) {
    return ((uint32_t) width * find_bits(depth) + 31) / 32 * 4;
}

void request_create_pixmap(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    uint32_t drawable = get32(request->data + 8);
    int width = get16(request->data + 12);
    int height = get16(request->data + 14);

    if (things_find(drawable, IS_WINDOW) == NULL && things_find(drawable, IS_PIXMAP) == NULL) {
        fail(request, BAD_DRAWABLE, drawable);
        return;
    }
    if (width == 0 || height == 0 || find_bits(request->detail) == 0) {
        fail(request, BAD_VALUE, request->detail);
        return;
    }
    if (!clients_can_add(request, id)) {
        return;
    }
    struct Pixmap* pixmap = pixmap_new(width, height, request->detail);
    if (pixmap == NULL) {
        fail(request, BAD_ALLOC, 0);
        return;
    }
    things_add(&pixmap->thing, id, IS_PIXMAP, request->client);
}

void request_free_pixmap(const struct Request* request) {
    struct Thing* pixmap = things_find(get32(request->data + 4), IS_PIXMAP);

    if (pixmap == NULL) {
        fail(request, BAD_PIXMAP, get32(request->data + 4));
        return;
    }
    things_remove(pixmap);
    pixmap_release((struct Pixmap*) pixmap);
}

// ---- Copying ----

// Draw pixels where the target can be seen. The first one of them belongs at left and top of
// the box. Only the pixels that are in this box are there.
static void draw_pixels(const struct Target* target, const struct GC* gc, struct Box box, const uint32_t* pixels) {
    uint32_t mask = gc->depth == 32 ? UINT32_MAX : (1u << gc->depth) - 1;
    bool is_plain = gc->function == 3 && (gc->planes & mask) == mask;
    int width = box.right - box.left;

    for (int i = 0; i < target->region.count; i++) {
        struct Box part = box_cut(target->region.boxes[i], box);

        if (box_is_empty(part)) {
            continue;
        }
        for (int y = part.top; y < part.bottom; y++) {
            uint32_t* to = target->picture->pixels + (size_t) y * target->picture->width;
            const uint32_t* from = pixels + (size_t) (y - box.top) * width - box.left;

            if (is_plain) {
                memcpy(to + part.left, from + part.left, (part.right - part.left) * sizeof(uint32_t));
                continue;
            }
            for (int x = part.left; x < part.right; x++) {
                draw_pixel(gc, &to[x], from[x]);
            }
        }
        target_damage(target, part);
    }
}

// What couldn't be copied, because it wasn't there
static void tell_missing(const struct Request* request, const struct GC* gc, const struct Target* to, const struct Region* missing) {
    uint32_t id = get32(request->data + 8);
    struct Window* window = (struct Window*) things_find(id, IS_WINDOW);

    for (int i = 0; i < missing->count && window != NULL; i++) {
        window_clear(window, missing->boxes[i]);
    }
    if (!gc->wants_exposures) {
        return;
    }
    if (missing->count == 0) {
        uint8_t event[32] = { NO_EXPOSE };

        set32(event + 4, id);
        event[10] = request->code;
        send_event(request->client, event);
    }
    for (int i = 0; i < missing->count; i++) {
        struct Box box = box_move(missing->boxes[i], -to->x, -to->y);
        uint8_t event[32] = { GRAPHICS_EXPOSE };

        set32(event + 4, id);
        set16(event + 8, box.left);
        set16(event + 10, box.top);
        set16(event + 12, box.right - box.left);
        set16(event + 14, box.bottom - box.top);
        set16(event + 18, missing->count - 1 - i);
        event[20] = request->code;
        send_event(request->client, event);
    }
}

static void copy(const struct Request* request, bool is_plane, uint32_t plane) {
    const uint8_t* data = request->data;
    struct Target from;
    struct Target to;
    struct GC* gc;

    if (!gc_find(request, get32(data + 12), &gc) || !target_find(request, get32(data + 4), gc->draws_over_children, &from)) {
        return;
    }
    if (!target_find(request, get32(data + 8), gc->draws_over_children, &to)) {
        target_free(&from);
        return;
    }
    int x = from.x + (int16_t) get16(data + 16);
    int y = from.y + (int16_t) get16(data + 18);
    int move_x = to.x + (int16_t) get16(data + 20) - x;
    int move_y = to.y + (int16_t) get16(data + 22) - y;
    struct Box wanted = { x, y, x + get16(data + 24), y + get16(data + 26) };

    if (to.depth != gc->depth || (!is_plane && from.depth != to.depth)) {
        fail(request, BAD_MATCH, 0);
    } else {
        struct Region missing = { 0 };

        if (gc->has_clip) {
            region_cut_with(&to.region, &gc->clip, to.x + gc->clip_x, to.y + gc->clip_y);
        }
        region_add(&missing, box_move(wanted, move_x, move_y));
        for (int i = 0; i < from.region.count; i++) {
            region_remove(&missing, box_move(from.region.boxes[i], move_x, move_y));
        }
        region_cut_with(&missing, &to.region, 0, 0);

        // only what both have. First to another place, because they can overlap.
        struct Box place = box_cut(box_move(box_cut(wanted, region_around(&from.region)), move_x, move_y), region_around(&to.region));
        if (!box_is_empty(place) && from.picture != NULL && to.picture != NULL) {
            int width = place.right - place.left;
            uint32_t* pixels = x_alloc((size_t) width * (place.bottom - place.top) * sizeof(uint32_t));

            if (pixels == NULL) {
                fail(request, BAD_ALLOC, 0);
            } else {
                for (int row = place.top; row < place.bottom; row++) {
                    const uint32_t* source = from.picture->pixels + (size_t) (row - move_y) * from.picture->width + place.left - move_x;
                    uint32_t* copied = pixels + (size_t) (row - place.top) * width;

                    memcpy(copied, source, width * sizeof(uint32_t));
                    for (int i = 0; i < width && is_plane; i++) {
                        copied[i] = copied[i] & plane ? gc->color : gc->background;
                    }
                }
                for (int i = 0; i < missing.count; i++) {
                    region_remove(&to.region, missing.boxes[i]);
                }
                draw_pixels(&to, gc, place, pixels);
                x_free(pixels);
            }
        }
        tell_missing(request, gc, &to, &missing);
        region_free(&missing);
    }
    target_free(&from);
    target_free(&to);
}

void request_copy_area(const struct Request* request) {
    copy(request, false, 0);
}

void request_copy_plane(const struct Request* request) {
    copy(request, true, get32(request->data + 28));
}

// ---- Sending and getting ----

static uint32_t read_pixel(const uint8_t* row, int x, int bits) {
    switch (bits) {
        case 1: return row[x / 8] >> x % 8 & 1;
        case 8: return row[x];
        case 16: return get16(row + x * 2);
        default: return get32(row + x * 4);
    }
}

void request_put_image(const struct Request* request) {
    const uint8_t* data = request->data;
    int width = get16(data + 12);
    int height = get16(data + 14);
    int x = (int16_t) get16(data + 16);
    int y = (int16_t) get16(data + 18);
    int skip = data[20]; // bits at the start of each row
    int depth = data[21];
    int format = request->detail;
    struct Target target;
    struct GC* gc;

    if (!drawing_start(request, &target, &gc)) {
        return;
    }
    uint32_t row_size = format == 2 ? image_row_size(width, depth) : ((uint32_t) width + skip + 31) / 32 * 4;
    int planes = format == 2 ? 1 : depth;
    if (format > 2 || find_bits(depth) == 0 || (format == 0 ? depth != 1 : depth != target.depth) || (format == 2 && skip != 0)) {
        fail(request, BAD_MATCH, 0);
    } else if (24 + (uint64_t) row_size * height * planes > request->size) {
        fail(request, BAD_LENGTH, 0);
    } else if (width > 0 && height > 0) {
        uint32_t* pixels = x_alloc((size_t) width * height * sizeof(uint32_t));
        int bits = format == 2 ? find_bits(depth) : 1;

        if (pixels == NULL) {
            fail(request, BAD_ALLOC, 0);
        }
        for (int plane = 0; plane < planes && pixels != NULL; plane++) {
            for (int row = 0; row < height; row++) {
                const uint8_t* from = data + 24 + (size_t) (plane * height + row) * row_size;
                uint32_t* to = pixels + (size_t) row * width;

                if (bits == 32) {
                    memcpy(to, from, width * sizeof(uint32_t));
                    continue;
                }
                for (int column = 0; column < width; column++) {
                    to[column] = to[column] << 1 | read_pixel(from, column + skip, bits);
                    to[column] = bits == 1 ? to[column] : read_pixel(from, column, bits);
                }
            }
        }
        if (pixels != NULL) {
            for (int i = 0; i < width * height && format == 0; i++) {
                pixels[i] = pixels[i] ? gc->color : gc->background;
            }
            draw_pixels(&target, gc, (struct Box) { target.x + x, target.y + y, target.x + x + width, target.y + y + height }, pixels);
            x_free(pixels);
        }
    }
    target_free(&target);
}

static int count_bits(uint32_t value) {
    int count = 0;

    for (; value != 0; value &= value - 1) {
        count++;
    }
    return count;
}

void request_get_image(const struct Request* request) {
    const uint8_t* data = request->data;
    int x = (int16_t) get16(data + 8);
    int y = (int16_t) get16(data + 10);
    int width = get16(data + 12);
    int height = get16(data + 14);
    uint32_t planes = get32(data + 16);
    bool is_whole = request->detail == 2;
    struct Target target;

    if (!target_find(request, get32(data + 4), true, &target)) {
        return;
    }
    planes &= target.depth == 32 ? UINT32_MAX : (1u << target.depth) - 1;
    uint32_t row_size = image_row_size(width, is_whole ? target.depth : 1);
    uint64_t size = (uint64_t) row_size * height * (is_whole ? 1 : count_bits(planes));
    if (request->detail != 1 && !is_whole) {
        fail(request, BAD_VALUE, request->detail);
    } else if (width == 0 || height == 0 || x < 0 || y < 0 || x + width > target.width || y + height > target.height) {
        fail(request, BAD_MATCH, 0);
    } else if (size > 256 * 1024 * 1024) {
        fail(request, BAD_ALLOC, 0);
    } else {
        int bits = is_whole ? find_bits(target.depth) : 1;
        uint8_t* to = answer(request, target.depth, size);

        set32(to + 8, target.window != NULL ? VISUAL_ID : 0);
        to += 32;
        for (int plane = 31; plane >= 0; plane--) {
            if (is_whole ? plane != 0 : !(planes & 1u << plane)) {
                continue;
            }
            for (int row = target.y + y; row < target.y + y + height; row++) {
                for (int column = 0; column < width && target.picture != NULL; column++) {
                    int place = target.x + x + column;
                    // a part of a window may be outside of the one around it
                    uint32_t pixel = place >= target.picture->width || row >= target.picture->height || place < 0 || row < 0 ? 0
                        : target.picture->pixels[(size_t) row * target.picture->width + place] & planes;

                    if (bits == 1) {
                        to[column / 8] |= (is_whole ? pixel & 1 : pixel >> plane & 1) << column % 8;
                    } else if (bits == 8) {
                        to[column] = pixel;
                    } else if (bits == 16) {
                        set16(to + column * 2, pixel);
                    } else {
                        set32(to + column * 4, pixel);
                    }
                }
                to += row_size;
            }
        }
    }
    target_free(&target);
}
