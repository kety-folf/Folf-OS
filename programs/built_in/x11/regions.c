#include "x.h"

struct Box box_cut(struct Box a, struct Box b) {
    return (struct Box) { bigger(a.left, b.left), bigger(a.top, b.top), smaller(a.right, b.right), smaller(a.bottom, b.bottom) };
}

struct Box box_move(struct Box box, int x, int y) {
    return (struct Box) { box.left + x, box.top + y, box.right + x, box.bottom + y };
}

struct Box box_join(struct Box a, struct Box b) {
    return box_is_empty(a) ? b : box_is_empty(b) ? a
        : (struct Box) { smaller(a.left, b.left), smaller(a.top, b.top), bigger(a.right, b.right), bigger(a.bottom, b.bottom) };
}

void region_clear(struct Region* region) {
    region->count = 0;
}

void region_free(struct Region* region) {
    x_free(region->boxes);
    *region = (struct Region) { 0 };
}

static void append(struct Region* region, struct Box box) {
    if (box_is_empty(box)) {
        return;
    }
    if (region->count == region->room) {
        region->room = region->room == 0 ? 4 : region->room * 2;
        region->boxes = x_resize(region->boxes, region->room * sizeof(struct Box));
        if (region->boxes == NULL) {
            exit(1);
        }
    }
    region->boxes[region->count++] = box;
}

void region_remove(struct Region* region, struct Box box) {
    int count = region->count;

    if (box_is_empty(box)) {
        return;
    }
    for (int i = 0; i < count; i++) {
        struct Box old = region->boxes[i];
        struct Box both = box_cut(old, box);

        if (box_is_empty(both)) {
            continue;
        }
        // what is left above, below, and on both sides
        region->boxes[i] = (struct Box) { old.left, old.top, old.right, both.top };
        append(region, (struct Box) { old.left, both.bottom, old.right, old.bottom });
        append(region, (struct Box) { old.left, both.top, both.left, both.bottom });
        append(region, (struct Box) { both.right, both.top, old.right, both.bottom });
    }
    region_cut(region, (struct Box) { INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX }); // without empty ones
}

void region_add(struct Region* region, struct Box box) {
    region_remove(region, box);
    append(region, box);
}

void region_cut(struct Region* region, struct Box box) {
    int count = 0;

    for (int i = 0; i < region->count; i++) {
        struct Box both = box_cut(region->boxes[i], box);

        if (!box_is_empty(both)) {
            region->boxes[count++] = both;
        }
    }
    region->count = count;
}

void region_cut_with(struct Region* region, const struct Region* other, int x, int y) {
    struct Region result = { 0 };

    for (int i = 0; i < region->count; i++) {
        for (int j = 0; j < other->count; j++) {
            append(&result, box_cut(region->boxes[i], box_move(other->boxes[j], x, y)));
        }
    }
    region_free(region);
    *region = result;
}

void region_copy(struct Region* to, const struct Region* from) {
    region_clear(to);
    for (int i = 0; i < from->count; i++) {
        append(to, from->boxes[i]);
    }
}

struct Box region_around(const struct Region* region) {
    struct Box box = { 0, 0, 0, 0 };

    for (int i = 0; i < region->count; i++) {
        box = box_join(box, region->boxes[i]);
    }
    return box;
}

void region_from_mask(struct Region* region, const struct Pixmap* mask) {
    region_clear(region);
    for (int y = 0; y < mask->height; y++) {
        const uint32_t* row = mask->pixels + (size_t) y * mask->width;

        for (int x = 0; x < mask->width; x++) {
            int start = x;

            while (x < mask->width && row[x] != 0) {
                x++;
            }
            if (x == start) {
                continue;
            }
            // most rows are like the one before
            struct Box box = { start, y, x, y + 1 };
            bool is_added = false;
            for (int i = region->count - 1; i >= 0 && region->boxes[i].bottom >= y && !is_added; i--) {
                if (region->boxes[i].bottom == y && region->boxes[i].left == start && region->boxes[i].right == x) {
                    region->boxes[i].bottom++;
                    is_added = true;
                }
            }
            if (!is_added) {
                region_add(region, box);
            }
        }
    }
}
