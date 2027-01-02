#include "x.h"

#include "pixels.h"

// The extension RENDER: pictures that are partly transparent, letters that programs bring
// along, and shapes with smooth edges. Most newer programs draw everything with this.
//
// Everything here ends up in composite(), which mixes one picture with another, row by row.
// In between, colors are 0xAARRGGBB, and the other three are already multiplied with alpha.

// ---- Pictures ----

enum PictureKind { A_DRAWABLE, A_COLOR, A_LINE, A_CIRCLE, A_CONE };
enum { REPEAT_NONE, REPEAT_NORMAL, REPEAT_PAD, REPEAT_REFLECT };

#define NUM_SHADES 1024

struct Picture {
    struct Thing thing;
    enum PictureKind kind;
    uint32_t drawable; // the number of a window, if pixmap is NULL
    struct Pixmap* pixmap;
    int depth; // this also says what the format is
    uint32_t color;
    uint8_t repeat;
    bool is_over_children;
    bool has_component_alpha; // a mask with a value for each color
    bool is_sharp; // edges aren't smooth
    bool is_smooth; // when its size changes
    bool has_transform;
    double transform[3][3];
    bool has_clip;
    struct Region clip;
    int clip_x;
    int clip_y;
    double places[6]; // of a gradient
    uint32_t* shades; // from its start to its end
};

static struct Picture* find_picture(const struct Request* request, uint32_t id) {
    struct Picture* picture = (struct Picture*) things_find(id, IS_PICTURE);

    if (picture == NULL) {
        fail(request, BAD_PICTURE, id);
    }
    return picture;
}

static struct Picture* new_picture(const struct Request* request, enum PictureKind kind) {
    uint32_t id = get32(request->data + 4);

    if (!clients_can_add(request, id)) {
        return NULL;
    }
    struct Picture* picture = x_need(sizeof(*picture));
    picture->kind = kind;
    things_add(&picture->thing, id, IS_PICTURE, request->client);
    return picture;
}

void picture_destroy(struct Thing* thing) {
    struct Picture* picture = (struct Picture*) thing;

    things_remove(thing);
    pixmap_release(picture->pixmap);
    region_free(&picture->clip);
    x_free(picture->shades);
    x_free(picture);
}

// The number of a format is its place here, starting with 1.
static const struct {
    uint8_t depth;
    uint8_t shifts[4]; // red, green, blue, alpha
    uint8_t masks[4];
} formats[] = {
    { 32, { 16, 8, 0, 24 }, { 255, 255, 255, 255 } },
    { 24, { 16, 8, 0, 0 }, { 255, 255, 255, 0 } },
    { 8, { 0, 0, 0, 0 }, { 0, 0, 0, 255 } },
    { 4, { 0, 0, 0, 0 }, { 0, 0, 0, 15 } },
    { 1, { 0, 0, 0, 0 }, { 0, 0, 0, 1 } },
    { 16, { 11, 5, 0, 0 }, { 31, 63, 31, 0 } },
};
#define NUM_FORMATS 6

static int format_depth(const struct Request* request, uint32_t format) {
    if (format == 0 || format > NUM_FORMATS) {
        fail(request, BAD_PICT_FORMAT, format);
        return 0;
    }
    return formats[format - 1].depth;
}

static bool set_values(const struct Request* request, struct Picture* picture, uint32_t mask, const uint8_t* value) {
    for (int i = 0; i < 13; i++) {
        if (!(mask & 1u << i)) {
            continue;
        }
        if (value + 4 > request->data + request->size) {
            fail(request, BAD_LENGTH, 0);
            return false;
        }
        uint32_t number = get32(value);
        value += 4;
        switch (i) {
            case 0:
                picture->repeat = number & 3;
                break;
            case 4:
                picture->clip_x = (int16_t) number;
                break;
            case 5:
                picture->clip_y = (int16_t) number;
                break;
            case 6: {
                const struct Pixmap* pixmap = (struct Pixmap*) things_find(number, IS_PIXMAP);

                picture->has_clip = number != 0;
                if (number != 0 && (pixmap == NULL || pixmap->depth != 1)) {
                    picture->has_clip = false;
                    fail(request, pixmap == NULL ? BAD_PIXMAP : BAD_MATCH, number);
                    return false;
                }
                if (number != 0) {
                    region_from_mask(&picture->clip, pixmap);
                }
                break;
            }
            case 8:
                picture->is_over_children = number == 1;
                break;
            case 9:
                picture->is_sharp = number == 1;
                break;
            case 12:
                picture->has_component_alpha = number != 0;
                break;
        }
    }
    return true;
}

static void create_picture(const struct Request* request) {
    uint32_t drawable = get32(request->data + 8);
    struct Pixmap* pixmap = (struct Pixmap*) things_find(drawable, IS_PIXMAP);
    int depth = format_depth(request, get32(request->data + 12));

    if (depth == 0) {
        return;
    }
    if (pixmap == NULL && things_find(drawable, IS_WINDOW) == NULL) {
        fail(request, BAD_DRAWABLE, drawable);
        return;
    }
    if (depth != (pixmap != NULL ? pixmap->depth : 24)) {
        fail(request, BAD_MATCH, 0);
        return;
    }
    struct Picture* picture = new_picture(request, A_DRAWABLE);
    if (picture == NULL) {
        return;
    }
    picture->drawable = drawable;
    picture->pixmap = pixmap;
    picture->depth = depth;
    if (pixmap != NULL) {
        pixmap->users++;
    }
    if (!set_values(request, picture, get32(request->data + 16), request->data + 20)) {
        picture_destroy(&picture->thing);
    }
}

static void set_clip(const struct Request* request, struct Picture* picture) {
    picture->clip_x = (int16_t) get16(request->data + 8);
    picture->clip_y = (int16_t) get16(request->data + 10);
    picture->has_clip = true;
    region_clear(&picture->clip);
    for (const uint8_t* data = request->data + 12; data + 8 <= request->data + request->size; data += 8) {
        int x = (int16_t) get16(data);
        int y = (int16_t) get16(data + 2);

        region_add(&picture->clip, (struct Box) { x, y, x + get16(data + 4), y + get16(data + 6) });
    }
}

// ---- Colors ----

static uint32_t multiply(uint32_t a, uint32_t b) { // both are up to 255
    uint32_t both = a * b + 128;

    return (both + (both >> 8)) >> 8;
}

static uint32_t multiply_color(uint32_t color, uint32_t by) {
    uint32_t odd = (color >> 8 & 0xFF00FF) * by + 0x800080;
    uint32_t even = (color & 0xFF00FF) * by + 0x800080;

    odd = (odd + (odd >> 8 & 0xFF00FF)) & 0xFF00FF00;
    even = (even + (even >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF;
    return odd | even;
}

static uint32_t read_color(const uint8_t* data) { // red, green, blue, alpha with 16 bits each
    return (uint32_t) data[7] << 24 | data[1] << 16 | data[3] << 8 | data[5];
}

static uint32_t to_color(uint32_t pixel, int depth) {
    switch (depth) {
        case 32: return pixel;
        case 24: return pixel | 0xFF000000;
        case 16: {
            uint32_t red = pixel >> 11 & 31;
            uint32_t green = pixel >> 5 & 63;
            uint32_t blue = pixel & 31;

            return 0xFF000000 | (red << 3 | red >> 2) << 16 | (green << 2 | green >> 4) << 8 | blue << 3 | blue >> 2;
        }
        case 8: return pixel << 24;
        case 4: return pixel * 17 << 24;
        default: return pixel & 1 ? 0xFF000000 : 0;
    }
}

static uint32_t to_pixel(uint32_t color, int depth) {
    switch (depth) {
        case 32: return color;
        case 24: return color & 0xFFFFFF;
        case 16: return (color >> 19 & 31) << 11 | (color >> 10 & 63) << 5 | (color >> 3 & 31);
        case 8: return color >> 24;
        case 4: return color >> 28;
        default: return color >> 31;
    }
}

// ---- Mixing ----

#define MOST_MIX 13
#define MIX_SOURCE 1
#define MIX_OVER 3
#define MIX_ADD 12

// How much of the source and of what is there stays, from 0 to 255
static void find_parts(int mix, uint32_t source, uint32_t old, uint32_t* of_source, uint32_t* of_old) {
    static const uint8_t parts[MOST_MIX + 1][2] = { // 0 nothing, 1 all, 2 alpha of the other, 3 the rest of that
        { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 3 }, { 3, 1 }, { 2, 0 }, { 0, 2 }, { 3, 0 }, { 0, 3 }, { 2, 3 }, { 3, 2 }, { 3, 3 }, { 1, 1 }, { 1, 1 },
    };
    const uint32_t source_parts[] = { 0, 255, old, 255 - old };
    const uint32_t old_parts[] = { 0, 255, source, 255 - source };

    *of_source = source_parts[parts[mix][0]];
    *of_old = old_parts[parts[mix][1]];
    if (mix == MOST_MIX && source > 255 - old) {
        *of_source = (255 - old) * 255 / source; // only as much as still fits
    }
}

static uint32_t add_colors(uint32_t a, uint32_t b) {
    uint32_t result = 0;

    for (int i = 0; i < 32; i += 8) {
        uint32_t sum = (a >> i & 0xFF) + (b >> i & 0xFF);

        result |= (sum > 255 ? 255 : sum) << i;
    }
    return result;
}

static uint32_t mix_colors(int mix, uint32_t source, uint32_t old) {
    uint32_t of_source;
    uint32_t of_old;

    if (mix == MIX_OVER) {
        uint32_t alpha = source >> 24;

        return alpha == 255 ? source : source == 0 ? old : add_colors(source, multiply_color(old, 255 - alpha));
    }
    find_parts(mix, source >> 24, old >> 24, &of_source, &of_old);
    return add_colors(multiply_color(source, of_source), multiply_color(old, of_old));
}

// The same with a mask that is different for each color
static uint32_t mix_each(int mix, uint32_t source, uint32_t mask, uint32_t old) {
    uint32_t result = 0;

    for (int i = 0; i < 32; i += 8) {
        uint32_t part = mask >> i & 0xFF;
        uint32_t color = multiply(source >> i & 0xFF, part);
        uint32_t of_source;
        uint32_t of_old;

        find_parts(mix, multiply(source >> 24, part), old >> 24, &of_source, &of_old);
        uint32_t sum = multiply(color, of_source) + multiply(old >> i & 0xFF, of_old);
        result |= (sum > 255 ? 255 : sum) << i;
    }
    return result;
}

// ---- Reading pictures ----

// Where the pixels of a picture are right now
struct Source {
    const struct Picture* picture;
    struct Target target; // for a drawable
};

static bool source_start(const struct Request* request, const struct Picture* picture, struct Source* source) {
    *source = (struct Source) { .picture = picture };
    if (picture->kind != A_DRAWABLE) {
        return true;
    }
    if (picture->pixmap != NULL) {
        struct Pixmap* pixmap = picture->pixmap;

        source->target = (struct Target) { .picture = pixmap, .width = pixmap->width, .height = pixmap->height, .depth = pixmap->depth };
        region_add(&source->target.region, (struct Box) { 0, 0, pixmap->width, pixmap->height });
        return true;
    }
    return target_find(request, picture->drawable, picture->is_over_children, &source->target);
}

static int floor_of(double value) {
    if (value > 1e9 || value < -1e9) {
        return value > 0 ? 1000000000 : -1000000000;
    }
    int whole = value;

    return whole > value ? whole - 1 : whole;
}

// The place inside of a size, or -1
static int repeat_place(int place, int size, int repeat) {
    if (place >= 0 && place < size) {
        return place;
    }
    switch (repeat) {
        case REPEAT_NONE:
            return -1;
        case REPEAT_PAD:
            return place < 0 ? 0 : size - 1;
        case REPEAT_NORMAL:
            place %= size;
            return place < 0 ? place + size : place;
        default:
            place %= 2 * size;
            place = place < 0 ? place + 2 * size : place;
            return place < size ? place : 2 * size - 1 - place;
    }
}

static uint32_t read_at(const struct Source* source, int x, int y) {
    const struct Target* target = &source->target;

    x = repeat_place(x, target->width, source->picture->repeat);
    y = repeat_place(y, target->height, source->picture->repeat);
    if (x < 0 || y < 0 || target->picture == NULL) {
        return 0;
    }
    x += target->x;
    y += target->y;
    if (x < 0 || y < 0 || x >= target->picture->width || y >= target->picture->height) {
        return 0; // a window can be bigger than the one around it
    }
    return to_color(target->picture->pixels[(size_t) y * target->picture->width + x], target->depth);
}

static uint32_t read_between(const struct Source* source, double x, double y) {
    x -= 0.5;
    y -= 0.5;
    int left = floor_of(x);
    int top = floor_of(y);
    uint32_t right_part = (x - left) * 256;
    uint32_t bottom_part = (y - top) * 256;
    uint32_t colors[4] = { read_at(source, left, top), read_at(source, left + 1, top), read_at(source, left, top + 1), read_at(source, left + 1, top + 1) };
    uint32_t result = 0;

    for (int i = 0; i < 32; i += 8) {
        uint32_t above = (colors[0] >> i & 0xFF) * (256 - right_part) + (colors[1] >> i & 0xFF) * right_part;
        uint32_t below = (colors[2] >> i & 0xFF) * (256 - right_part) + (colors[3] >> i & 0xFF) * right_part;

        result |= (above * (256 - bottom_part) + below * bottom_part + 32768) >> 16 << i;
    }
    return result;
}

static double find_angle(double x, double y) { // from 0 to 1, for a whole turn
    const double pi = 3.14159265358979;
    double ax = x < 0 ? -x : x;
    double ay = y < 0 ? -y : y;

    if (ax == 0 && ay == 0) {
        return 0;
    }
    double part = ax > ay ? ay / ax : ax / ay;
    double square = part * part;
    double angle = part * (0.99997726 + square * (-0.33262347 + square * (0.19354346 + square * (-0.11643287 + square * (0.05265332 - square * 0.01172120)))));
    angle = ax > ay ? angle : pi / 2 - angle;
    angle = x < 0 ? pi - angle : angle;
    angle = y < 0 ? 2 * pi - angle : angle;
    return angle / (2 * pi);
}

static uint32_t read_shade(const struct Picture* picture, double place) {
    if (place < 0 || place > 1) {
        if (picture->repeat == REPEAT_NONE) {
            return 0;
        }
        if (picture->repeat == REPEAT_PAD) {
            place = place < 0 ? 0 : 1;
        } else {
            int whole = floor_of(place);

            place -= whole;
            place = picture->repeat == REPEAT_REFLECT && whole & 1 ? 1 - place : place;
            place = place < 0 ? 0 : place > 1 ? 1 : place;
        }
    }
    return picture->shades[(int) (place * (NUM_SHADES - 1) + 0.5)];
}

static uint32_t read_gradient(const struct Picture* picture, double x, double y) {
    const double* places = picture->places;

    if (picture->kind == A_LINE) {
        double width = places[2] - places[0];
        double height = places[3] - places[1];
        double length = width * width + height * height;

        return read_shade(picture, length == 0 ? 0 : ((x - places[0]) * width + (y - places[1]) * height) / length);
    }
    if (picture->kind == A_CONE) {
        double place = find_angle(x - places[0], -(y - places[1])) - places[2] / 360;

        return read_shade(picture, place - floor_of(place));
    }

    // between two circles: find the biggest one in between that goes through here
    double width = places[2] - places[0];
    double height = places[3] - places[1];
    double grow = places[5] - places[4];
    double a = width * width + height * height - grow * grow;
    double b = (x - places[0]) * width + (y - places[1]) * height + places[4] * grow;
    double c = (x - places[0]) * (x - places[0]) + (y - places[1]) * (y - places[1]) - places[4] * places[4];
    double found[2];
    int count = 0;
    if (a == 0) {
        if (b == 0) {
            return 0;
        }
        found[count++] = c / (2 * b);
    } else {
        double rest = b * b - a * c;

        if (rest < 0) {
            return 0;
        }
        rest = shape_root(rest);
        found[count++] = a > 0 ? (b + rest) / a : (b - rest) / a;
        found[count++] = a > 0 ? (b - rest) / a : (b + rest) / a;
    }
    for (int i = 0; i < count; i++) {
        if (places[4] + found[i] * grow >= 0 && (picture->repeat != REPEAT_NONE || (found[i] >= 0 && found[i] <= 1))) {
            return read_shade(picture, found[i]);
        }
    }
    return 0;
}

static void read_row(const struct Source* source, int x, int y, int count, uint32_t* colors) {
    const struct Picture* picture = source->picture;
    const struct Target* target = &source->target;

    if (picture->kind == A_COLOR) {
        for (int i = 0; i < count; i++) {
            colors[i] = picture->color;
        }
        return;
    }
    if (picture->kind == A_DRAWABLE && !picture->has_transform) {
        // most are simple: a whole row that is there
        if (x >= 0 && y >= 0 && x + count <= target->width && y < target->height && target->picture != NULL && target->window == NULL) {
            const uint32_t* from = target->picture->pixels + (size_t) y * target->picture->width + x;

            for (int i = 0; i < count; i++) {
                colors[i] = to_color(from[i], target->depth);
            }
            return;
        }
        for (int i = 0; i < count; i++) {
            colors[i] = read_at(source, x + i, y);
        }
        return;
    }
    for (int i = 0; i < count; i++) {
        double place_x = x + i + 0.5;
        double place_y = y + 0.5;

        if (picture->has_transform) {
            const double (*by)[3] = picture->transform;
            double new_x = by[0][0] * place_x + by[0][1] * place_y + by[0][2];
            double new_y = by[1][0] * place_x + by[1][1] * place_y + by[1][2];
            double scale = by[2][0] * place_x + by[2][1] * place_y + by[2][2];

            if (scale == 0) {
                colors[i] = 0;
                continue;
            }
            place_x = new_x / scale;
            place_y = new_y / scale;
        }
        colors[i] = picture->kind != A_DRAWABLE ? read_gradient(picture, place_x, place_y) : picture->is_smooth ? read_between(source, place_x, place_y)
            : read_at(source, floor_of(place_x - 0.00001), floor_of(place_y - 0.00001)); // the left one, if it is exactly between two
    }
}

// ---- Mixing pictures ----

// What a shape or letter covers
struct Cover {
    struct Box place; // in the drawable
    const uint8_t* alphas; // either this, for each pixel
    const uint32_t* colors; // or this, with a value for each color
};

static bool painting_start(const struct Request* request, struct Picture* picture, struct Source* to) {
    if (picture->kind != A_DRAWABLE) {
        fail(request, BAD_DRAWABLE, picture->thing.id);
        return false;
    }
    if (!source_start(request, picture, to)) {
        return false;
    }
    if (picture->has_clip) {
        region_cut_with(&to->target.region, &picture->clip, to->target.x + picture->clip_x, to->target.y + picture->clip_y);
    }
    return true;
}

// Mix one picture into another. box is in the drawable, and the others are moved by their x
// and y from there. Either mask or cover can be there, or none.
static void composite(int mix, const struct Source* to, struct Box box, const struct Source* from, int from_x, int from_y,
    const struct Source* mask, int mask_x, int mask_y, const struct Cover* cover) {
    static uint32_t* colors; // rows
    static uint32_t* masks;
    static int room;
    const struct Target* target = &to->target;
    struct Box all = box_move(box, target->x, target->y);
    bool has_each = (mask != NULL && mask->picture->has_component_alpha) || (cover != NULL && cover->colors != NULL);
    // going down would change what is still needed
    bool is_upward = from->target.picture == target->picture && from->target.picture != NULL && from_y + from->target.y < target->y;

    if (target->picture == NULL) {
        return;
    }
    for (int i = 0; i < target->region.count; i++) {
        struct Box part = box_cut(target->region.boxes[i], all);
        int width = part.right - part.left;

        if (box_is_empty(part)) {
            continue;
        }
        if (width > room) {
            room = width + 1024;
            x_free(colors);
            x_free(masks);
            colors = x_need(room * sizeof(uint32_t));
            masks = x_need(room * sizeof(uint32_t));
        }
        for (int row = 0; row < part.bottom - part.top; row++) {
            int y = is_upward ? part.bottom - 1 - row : part.top + row;
            uint32_t* pixels = target->picture->pixels + (size_t) y * target->picture->width + part.left;
            int inner_x = part.left - target->x;
            int inner_y = y - target->y;

            if (mask != NULL) {
                read_row(mask, inner_x + mask_x, inner_y + mask_y, width, masks);
            } else if (cover != NULL) {
                size_t start = (size_t) (inner_y - cover->place.top) * (cover->place.right - cover->place.left) + inner_x - cover->place.left;

                for (int x = 0; x < width; x++) {
                    masks[x] = cover->colors != NULL ? cover->colors[start + x] : (uint32_t) cover->alphas[start + x] << 24;
                }
            }
            read_row(from, inner_x + from_x, inner_y + from_y, width, colors);
            for (int x = 0; x < width; x++) {
                uint32_t color = colors[x];

                if (mask != NULL || cover != NULL) {
                    if (has_each) {
                        pixels[x] = to_pixel(mix_each(mix, color, masks[x], to_color(pixels[x], target->depth)), target->depth);
                        continue;
                    }
                    color = masks[x] >> 24 == 255 ? color : multiply_color(color, masks[x] >> 24);
                }
                if (mix == MIX_OVER && color == 0) {
                    continue;
                }
                pixels[x] = to_pixel(mix == MIX_SOURCE ? color : mix_colors(mix, color, to_color(pixels[x], target->depth)), target->depth);
            }
        }
        target_damage(target, part);
    }
}

static bool check_mix(const struct Request* request, int mix) {
    if (mix > MOST_MIX) {
        fail(request, BAD_PICT_OP, mix);
        return false;
    }
    return true;
}

static void request_composite(const struct Request* request) {
    const uint8_t* data = request->data;
    int mix = data[4];
    struct Picture* picture = find_picture(request, get32(data + 8));
    struct Picture* mask_picture = get32(data + 12) == 0 ? NULL : find_picture(request, get32(data + 12));
    struct Picture* to_picture = find_picture(request, get32(data + 16));
    struct Source from = { 0 };
    struct Source mask = { 0 };
    struct Source to = { 0 };
    int x = (int16_t) get16(data + 28);
    int y = (int16_t) get16(data + 30);

    if (picture == NULL || to_picture == NULL || (mask_picture == NULL && get32(data + 12) != 0) || !check_mix(request, mix)) {
        return;
    }
    if (source_start(request, picture, &from) && (mask_picture == NULL || source_start(request, mask_picture, &mask))
        && painting_start(request, to_picture, &to)) {
        composite(mix, &to, (struct Box) { x, y, x + get16(data + 32), y + get16(data + 34) }, &from, (int16_t) get16(data + 20) - x,
            (int16_t) get16(data + 22) - y, mask_picture != NULL ? &mask : NULL, (int16_t) get16(data + 24) - x, (int16_t) get16(data + 26) - y, NULL);
    }
    target_free(&from.target);
    target_free(&mask.target);
    target_free(&to.target);
}

static void request_fill(const struct Request* request) {
    struct Picture* to_picture = find_picture(request, get32(request->data + 8));
    struct Picture color = { .kind = A_COLOR, .color = read_color(request->data + 12) };
    struct Source from = { .picture = &color };
    struct Source to = { 0 };

    if (to_picture == NULL || !check_mix(request, request->data[4])) {
        return;
    }
    if (painting_start(request, to_picture, &to)) {
        for (const uint8_t* data = request->data + 20; data + 8 <= request->data + request->size; data += 8) {
            int x = (int16_t) get16(data);
            int y = (int16_t) get16(data + 2);

            composite(request->data[4], &to, (struct Box) { x, y, x + get16(data + 4), y + get16(data + 6) }, &from, 0, 0, NULL, 0, 0, NULL);
        }
    }
    target_free(&to.target);
}

// ---- Shapes ----

#define SUB_ROWS 16 // how often each row of pixels is looked at, for smooth edges
#define FULL (SUB_ROWS * 256)

struct Side { // a line from top to bottom
    double x;
    double y;
    double slope; // how much x changes for 1 down
};

struct Trapezoid {
    double top;
    double bottom;
    struct Side left;
    struct Side right;
};

static double read_fixed(const uint8_t* data) {
    return (int32_t) get32(data) / 65536.0;
}

static struct Side make_side(double x, double y, double other_x, double other_y) {
    return (struct Side) { x, y, other_y == y ? 0 : (other_x - x) / (other_y - y) };
}

static double side_at(const struct Side* side, double y) {
    return side->x + (y - side->y) * side->slope;
}

static double limit(double value, double least, double most) {
    return value < least ? least : value > most ? most : value;
}

static struct Box trapezoid_box(const struct Trapezoid* shape) {
    double lefts[2] = { side_at(&shape->left, shape->top), side_at(&shape->left, shape->bottom) };
    double rights[2] = { side_at(&shape->right, shape->top), side_at(&shape->right, shape->bottom) };
    double left = lefts[0] < lefts[1] ? lefts[0] : lefts[1];
    double right = rights[0] > rights[1] ? rights[0] : rights[1];

    return (struct Box) { floor_of(left), floor_of(shape->top), floor_of(right) + 1, floor_of(shape->bottom) + 1 };
}

// Add how much of each pixel is covered. FULL is all of it.
static void cover_trapezoid(const struct Trapezoid* shape, struct Box place, uint16_t* covered, bool is_sharp) {
    int width = place.right - place.left;
    int rows = is_sharp ? 1 : SUB_ROWS;
    int first = bigger(floor_of(shape->top), place.top);
    int last = smaller(floor_of(shape->bottom), place.bottom - 1);

    for (int y = first; y <= last; y++) {
        uint16_t* row = covered + (size_t) (y - place.top) * width;

        for (int i = 0; i < rows; i++) {
            double middle = y + (i + 0.5) / rows;

            if (middle < shape->top || middle >= shape->bottom) {
                continue;
            }
            double left = limit(side_at(&shape->left, middle) - place.left, 0, width);
            double right = limit(side_at(&shape->right, middle) - place.left, 0, width);
            if (right <= left) {
                continue;
            }
            if (is_sharp) {
                for (int x = floor_of(left + 0.5); x < floor_of(right + 0.5); x++) {
                    row[x] = FULL;
                }
                continue;
            }
            int from = left * 256;
            int to = right * 256;
            int x = from / 256;
            if (x == to / 256) {
                row[smaller(x, width - 1)] += to - from;
                continue;
            }
            row[x] += 256 - from % 256;
            for (x++; x < to / 256; x++) {
                row[x] += 256;
            }
            if (x < width) {
                row[x] += to % 256;
            }
        }
    }
}

// With these, even places that aren't covered change.
static bool changes_everything(int mix) {
    return mix <= 1 || (mix >= 5 && mix <= 7) || mix == 10;
}

// A list of shapes as one mask, or one by one
static void draw_shapes(const struct Request* request, const struct Trapezoid* shapes, int count, int start_x, int start_y) {
    const uint8_t* data = request->data;
    int mix = data[4];
    struct Picture* picture = find_picture(request, get32(data + 8));
    struct Picture* to_picture = find_picture(request, get32(data + 12));
    uint32_t mask_format = get32(data + 16);
    struct Source from = { 0 };
    struct Source to = { 0 };

    if (picture == NULL || to_picture == NULL || !check_mix(request, mix) || count == 0) {
        return;
    }
    bool is_sharp = mask_format != 0 ? format_depth(request, mask_format) == 1 : to_picture->is_sharp;
    if (source_start(request, picture, &from) && painting_start(request, to_picture, &to)) {
        struct Box seen = box_move(region_around(&to.target.region), -to.target.x, -to.target.y);
        int step = mask_format != 0 ? count : 1;

        for (int i = 0; i < count; i += step) {
            struct Box box = { 0 };

            for (int j = i; j < i + step; j++) {
                box = box_join(box, trapezoid_box(&shapes[j]));
            }
            box = changes_everything(mix) && step == count ? seen : box_cut(box, seen);
            if (box_is_empty(box)) {
                continue;
            }
            size_t size = (size_t) (box.right - box.left) * (box.bottom - box.top);
            uint16_t* covered = x_alloc(size * sizeof(uint16_t));
            if (covered == NULL) {
                fail(request, BAD_ALLOC, 0);
                break;
            }
            for (int j = i; j < i + step; j++) {
                cover_trapezoid(&shapes[j], box, covered, is_sharp);
                // nothing can be more than covered
                struct Box part = box_cut(trapezoid_box(&shapes[j]), box);
                for (int y = part.top; y < part.bottom; y++) {
                    uint16_t* row = covered + (size_t) (y - box.top) * (box.right - box.left);

                    for (int x = part.left - box.left; x < part.right - box.left; x++) {
                        row[x] = row[x] > FULL ? FULL : row[x];
                    }
                }
            }
            uint8_t* alphas = (uint8_t*) covered;
            for (size_t j = 0; j < size; j++) {
                alphas[j] = (covered[j] * 255 + FULL / 2) / FULL;
            }
            struct Cover cover = { box, alphas, NULL };
            composite(mix, &to, box, &from, (int16_t) get16(data + 20) - start_x, (int16_t) get16(data + 22) - start_y, NULL, 0, 0, &cover);
            x_free(covered);
        }
    }
    target_free(&from.target);
    target_free(&to.target);
}

static void request_trapezoids(const struct Request* request) {
    int count = (request->size - 24) / 40;
    struct Trapezoid* shapes = x_need(count * sizeof(*shapes));
    int used = 0;

    for (int i = 0; i < count; i++) {
        double places[10];

        for (int j = 0; j < 10; j++) {
            places[j] = read_fixed(request->data + 24 + i * 40 + j * 4);
        }
        if (places[1] > places[0] && places[3] != places[5] && places[7] != places[9]) {
            shapes[used++] = (struct Trapezoid) { places[0], places[1], make_side(places[2], places[3], places[4], places[5]),
                make_side(places[6], places[7], places[8], places[9]) };
        }
    }
    if (count > 0) {
        draw_shapes(request, shapes, used, floor_of(read_fixed(request->data + 32)), floor_of(read_fixed(request->data + 36)));
    }
    x_free(shapes);
}

// A triangle is two trapezoids, above and below the corner in the middle.
static int add_triangle(struct Trapezoid* shapes, const uint8_t* a, const uint8_t* b, const uint8_t* c) {
    const uint8_t* data[3] = { a, b, c };
    double corners[3][2];
    int count = 0;

    for (int i = 0; i < 3; i++) {
        double x = read_fixed(data[i]);
        double y = read_fixed(data[i] + 4);
        int place = i;

        for (; place > 0 && corners[place - 1][1] > y; place--) {
            corners[place][0] = corners[place - 1][0];
            corners[place][1] = corners[place - 1][1];
        }
        corners[place][0] = x;
        corners[place][1] = y;
    }
    struct Side whole = make_side(corners[0][0], corners[0][1], corners[2][0], corners[2][1]);
    bool is_right = corners[1][0] > side_at(&whole, corners[1][1]);
    for (int i = 0; i < 2; i++) {
        struct Side side = make_side(corners[i][0], corners[i][1], corners[i + 1][0], corners[i + 1][1]);

        if (corners[i + 1][1] > corners[i][1]) {
            shapes[count++] = (struct Trapezoid) { corners[i][1], corners[i + 1][1], is_right ? whole : side, is_right ? side : whole };
        }
    }
    return count;
}

static void request_triangles(const struct Request* request) {
    const uint8_t* spots = request->data + 24;
    int count = (request->size - 24) / 8;
    struct Trapezoid* shapes = x_need((count + 1) * 2 * sizeof(*shapes));
    int used = 0;

    if (request->detail == 11) {
        for (int i = 0; i + 2 < count; i += 3) {
            used += add_triangle(shapes + used, spots + i * 8, spots + i * 8 + 8, spots + i * 8 + 16);
        }
    } else {
        // each new corner makes another one: a strip with the last two, or a fan around the first
        for (int i = 2; i < count; i++) {
            used += add_triangle(shapes + used, request->detail == 13 ? spots : spots + (i - 2) * 8, spots + (i - 1) * 8, spots + i * 8);
        }
    }
    if (count > 2) {
        draw_shapes(request, shapes, used, floor_of(read_fixed(spots)), floor_of(read_fixed(spots + 4)));
    }
    x_free(shapes);
}

// ---- Letters ----

struct Glyph {
    struct Glyph* next;
    uint32_t number;
    int width;
    int height;
    int x; // from its left top to where the pen is
    int y;
    int step_x; // to the next one
    int step_y;
    uint8_t* alphas; // one of them
    uint32_t* colors;
};

#define NUM_GLYPH_LISTS 256

struct Glyphs {
    int users;
    int depth;
    struct Glyph* lists[NUM_GLYPH_LISTS];
};

struct GlyphSet {
    struct Thing thing;
    struct Glyphs* glyphs; // several sets can share them
};

static void free_glyph(struct Glyph* glyph) {
    x_free(glyph->alphas);
    x_free(glyph->colors);
    x_free(glyph);
}

void glyphs_release(struct Thing* thing) {
    struct GlyphSet* set = (struct GlyphSet*) thing;

    if (--set->glyphs->users == 0) {
        for (int i = 0; i < NUM_GLYPH_LISTS; i++) {
            while (set->glyphs->lists[i] != NULL) {
                struct Glyph* glyph = set->glyphs->lists[i];

                set->glyphs->lists[i] = glyph->next;
                free_glyph(glyph);
            }
        }
        x_free(set->glyphs);
    }
    x_free(set);
}

static struct GlyphSet* find_set(const struct Request* request, uint32_t id) {
    struct GlyphSet* set = (struct GlyphSet*) things_find(id, IS_GLYPHS);

    if (set == NULL) {
        fail(request, BAD_GLYPHSET, id);
    }
    return set;
}

static struct Glyph** find_glyph(struct Glyphs* glyphs, uint32_t number) {
    struct Glyph** place = &glyphs->lists[number % NUM_GLYPH_LISTS];

    while (*place != NULL && (*place)->number != number) {
        place = &(*place)->next;
    }
    return place;
}

static void request_create_set(const struct Request* request) {
    uint32_t id = get32(request->data + 4);
    bool is_new = request->detail == 17;
    struct GlyphSet* other = is_new ? NULL : find_set(request, get32(request->data + 8));
    int depth = is_new ? format_depth(request, get32(request->data + 8)) : 0;

    if ((is_new ? depth == 0 : other == NULL) || !clients_can_add(request, id)) {
        return;
    }
    struct GlyphSet* set = x_need(sizeof(*set));
    things_add(&set->thing, id, IS_GLYPHS, request->client);
    set->glyphs = is_new ? x_need(sizeof(struct Glyphs)) : other->glyphs;
    set->glyphs->users++;
    set->glyphs->depth = is_new ? depth : set->glyphs->depth;
}

static void request_free_set(const struct Request* request) {
    struct GlyphSet* set = find_set(request, get32(request->data + 4));

    if (set != NULL) {
        things_remove(&set->thing);
        glyphs_release(&set->thing);
    }
}

static void request_add_glyphs(const struct Request* request) {
    struct GlyphSet* set = find_set(request, get32(request->data + 4));
    uint32_t count = get32(request->data + 8);
    const uint8_t* end = request->data + request->size;

    if (set == NULL) {
        return;
    }
    if (count > (request->size - 12) / 16) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    const uint8_t* infos = request->data + 12 + count * 4;
    const uint8_t* data = infos + count * 12;
    int depth = set->glyphs->depth;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* info = infos + i * 12;
        int width = get16(info);
        int height = get16(info + 2);
        uint32_t row_size = image_row_size(width, depth);

        if ((uint64_t) row_size * height > (uint64_t) (end - data)) {
            fail(request, BAD_LENGTH, 0);
            return;
        }
        struct Glyph* glyph = x_need(sizeof(*glyph));
        *glyph = (struct Glyph) { NULL, get32(request->data + 12 + i * 4), width, height, (int16_t) get16(info + 4), (int16_t) get16(info + 6),
            (int16_t) get16(info + 8), (int16_t) get16(info + 10), NULL, NULL };
        bool has_colors = depth >= 16;
        size_t size = (size_t) width * height;
        glyph->alphas = has_colors ? NULL : x_alloc(size);
        glyph->colors = has_colors ? x_alloc(size * sizeof(uint32_t)) : NULL;
        if (glyph->alphas == NULL && glyph->colors == NULL) {
            free_glyph(glyph);
            fail(request, BAD_ALLOC, 0);
            return;
        }
        for (int y = 0; y < height; y++, data += row_size) {
            for (int x = 0; x < width; x++) {
                size_t place = (size_t) y * width + x;

                if (has_colors) {
                    glyph->colors[place] = to_color(depth == 16 ? get16(data + x * 2) : get32(data + x * 4), depth);
                } else {
                    glyph->alphas[place] = to_color(depth == 1 ? data[x / 8] >> x % 8 : data[x], depth) >> 24;
                }
            }
        }
        struct Glyph** place = find_glyph(set->glyphs, glyph->number);
        if (*place != NULL) {
            glyph->next = (*place)->next;
            free_glyph(*place);
        }
        *place = glyph;
    }
}

static void request_free_glyphs(const struct Request* request) {
    struct GlyphSet* set = find_set(request, get32(request->data + 4));

    for (uint32_t i = 8; set != NULL && i < request->size; i += 4) {
        struct Glyph** place = find_glyph(set->glyphs, get32(request->data + i));
        struct Glyph* glyph = *place;

        if (glyph != NULL) {
            *place = glyph->next;
            free_glyph(glyph);
        }
    }
}

static void request_draw_glyphs(const struct Request* request) {
    const uint8_t* data = request->data;
    const uint8_t* end = data + request->size;
    int mix = data[4];
    int size = request->detail == 23 ? 1 : request->detail == 24 ? 2 : 4; // of each number
    struct Picture* picture = find_picture(request, get32(data + 8));
    struct Picture* to_picture = find_picture(request, get32(data + 12));
    struct GlyphSet* set = find_set(request, get32(data + 20));
    struct Source from = { 0 };
    struct Source to = { 0 };
    int from_x = (int16_t) get16(data + 24);
    int from_y = (int16_t) get16(data + 26);
    int x = 0;
    int y = 0;
    bool is_first = true;

    if (picture == NULL || to_picture == NULL || set == NULL || !check_mix(request, mix)) {
        return;
    }
    if (source_start(request, picture, &from) && painting_start(request, to_picture, &to)) {
        struct Box seen = box_move(region_around(&to.target.region), -to.target.x, -to.target.y);

        data += 28;
        while (data + 8 <= end) {
            int count = data[0];

            if (count == 255) {
                // letters from another set from here on
                set = data + 12 <= end ? find_set(request, get32(data + 8)) : NULL;
                if (set == NULL) {
                    break;
                }
                data += 12;
                continue;
            }
            x += (int16_t) get16(data + 4);
            y += (int16_t) get16(data + 6);
            if (is_first) {
                from_x -= x;
                from_y -= y;
                is_first = false;
            }
            data += 8;
            if (data + count * size > end) {
                fail(request, BAD_LENGTH, 0);
                break;
            }
            for (int i = 0; i < count; i++) {
                const uint8_t* number = data + i * size;
                const struct Glyph* glyph = *find_glyph(set->glyphs, size == 1 ? number[0] : size == 2 ? get16(number) : get32(number));

                if (glyph == NULL) {
                    continue;
                }
                struct Box place = { x - glyph->x, y - glyph->y, x - glyph->x + glyph->width, y - glyph->y + glyph->height };
                struct Cover cover = { place, glyph->alphas, glyph->colors };
                struct Box box = box_cut(place, seen);
                if (!box_is_empty(box)) {
                    composite(mix, &to, box, &from, from_x, from_y, NULL, 0, 0, &cover);
                }
                x += glyph->step_x;
                y += glyph->step_y;
            }
            data += (count * size + 3) / 4 * 4;
        }
    }
    target_free(&from.target);
    target_free(&to.target);
}

// ---- Colors and gradients ----

static void request_color(const struct Request* request) {
    struct Picture* picture = new_picture(request, A_COLOR);

    if (picture != NULL) {
        picture->color = read_color(request->data + 8);
    }
}

static void make_shades(struct Picture* picture, const uint8_t* places, const uint8_t* colors, uint32_t count) {
    uint32_t next = 0;

    picture->shades = x_need(NUM_SHADES * sizeof(uint32_t));
    for (int i = 0; i < NUM_SHADES; i++) {
        double place = i / (double) (NUM_SHADES - 1);

        while (next < count && read_fixed(places + next * 4) <= place) {
            next++;
        }
        uint32_t before = next == 0 ? 0 : next - 1;
        uint32_t after = next == count ? count - 1 : next;
        double start = read_fixed(places + before * 4);
        double end = read_fixed(places + after * 4);
        double part = end > start ? limit((place - start) / (end - start), 0, 1) : 0;
        uint32_t values[4];

        for (int j = 0; j < 4; j++) {
            values[j] = (get16(colors + before * 8 + j * 2) * (1 - part) + get16(colors + after * 8 + j * 2) * part) / 257 + 0.5;
        }
        picture->shades[i] = values[3] << 24 | multiply(values[0], values[3]) << 16 | multiply(values[1], values[3]) << 8 | multiply(values[2], values[3]);
    }
}

static void request_gradient(const struct Request* request) {
    static const uint8_t num_places[] = { 4, 6, 3 };
    int kind = request->detail - 34;
    uint32_t start = 8 + num_places[kind] * 4;
    uint32_t count = start + 4 <= request->size ? get32(request->data + start) : 0;

    if (count == 0 || count > (request->size - start - 4) / 12) {
        fail(request, count == 0 ? BAD_VALUE : BAD_LENGTH, count);
        return;
    }
    struct Picture* picture = new_picture(request, A_LINE + kind);
    if (picture == NULL) {
        return;
    }
    for (int i = 0; i < num_places[kind]; i++) {
        picture->places[i] = read_fixed(request->data + 8 + i * 4);
    }
    make_shades(picture, request->data + start + 4, request->data + start + 4 + count * 4, count);
}

// ---- The rest ----

static void request_formats(const struct Request* request) {
    uint8_t* data = answer(request, 0, NUM_FORMATS * 28 + 8 + NUM_FORMATS * 8 + 8 + 4);

    set32(data + 8, NUM_FORMATS);
    set32(data + 12, 1); // screens
    set32(data + 16, NUM_FORMATS); // depths
    set32(data + 20, 1); // visuals
    set32(data + 24, 1);
    data += 32;
    for (int i = 0; i < NUM_FORMATS; i++) {
        set32(data, i + 1);
        data[4] = 1; // not with a list of colors
        data[5] = formats[i].depth;
        for (int j = 0; j < 4; j++) {
            set16(data + 8 + j * 4, formats[i].shifts[j]);
            set16(data + 10 + j * 4, formats[i].masks[j]);
        }
        data += 28;
    }
    set32(data, NUM_FORMATS);
    set32(data + 4, 2);
    data += 8;
    for (int i = 0; i < NUM_FORMATS; i++) {
        data[0] = formats[i].depth;
        if (formats[i].depth == 24) {
            set16(data + 2, 1);
            set32(data + 8, VISUAL_ID);
            set32(data + 12, i + 1);
            data += 8;
        }
        data += 8;
    }
}

static void request_filters(const struct Request* request) {
    static const char names[] = "\007nearest\010bilinear\004fast\004good\004best";
    uint8_t* data = answer(request, 0, 12 + sizeof(names) - 1);

    set32(data + 8, 5); // what they really are: fast is nearest, the next two are bilinear
    set32(data + 12, 5);
    data += 32;
    set16(data, UINT16_MAX);
    set16(data + 2, UINT16_MAX);
    set16(data + 4, 0);
    set16(data + 6, 1);
    set16(data + 8, 1);
    memcpy(data + 10, names, sizeof(names) - 1);
}

static void request_set_filter(const struct Request* request) {
    struct Picture* picture = find_picture(request, get32(request->data + 4));
    uint32_t length = get16(request->data + 8);

    if (picture == NULL || 12 + length > request->size) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    picture->is_smooth = length != 7 && !(length == 4 && request->data[12] == 'f'); // not nearest or fast
}

static void request_set_transform(const struct Request* request) {
    struct Picture* picture = find_picture(request, get32(request->data + 4));

    if (picture == NULL) {
        return;
    }
    picture->has_transform = false;
    for (int i = 0; i < 9; i++) {
        picture->transform[i / 3][i % 3] = read_fixed(request->data + 8 + i * 4);
        picture->has_transform |= picture->transform[i / 3][i % 3] != (i % 4 == 0 ? 1 : 0);
    }
}

void request_render(const struct Request* request) {
    static const uint8_t sizes[37] = {
        [0] = 12, [1] = 4, [4] = 20, [5] = 12, [6] = 12, [7] = 8, [8] = 36, [10] = 24, [11] = 24, [12] = 24, [13] = 24, [17] = 12, [18] = 12, [19] = 8,
        [20] = 12, [22] = 8, [23] = 28, [24] = 28, [25] = 28, [26] = 20, [27] = 16, [28] = 44, [29] = 8, [30] = 12, [31] = 8, [33] = 16, [34] = 28,
        [35] = 36, [36] = 24,
    };
    struct Picture* picture;
    uint8_t* data;

    if (request->detail >= sizeof(sizes) || sizes[request->detail] == 0) {
        fail(request, BAD_REQUEST, 0);
        return;
    }
    if (request->size < sizes[request->detail]) {
        fail(request, BAD_LENGTH, 0);
        return;
    }
    switch (request->detail) {
        case 0:
            data = answer(request, 0, 0);
            set32(data + 12, 10); // version 0.10
            break;
        case 1:
            request_formats(request);
            break;
        case 4:
            create_picture(request);
            break;
        case 5:
            picture = find_picture(request, get32(request->data + 4));
            if (picture != NULL) {
                set_values(request, picture, get32(request->data + 8), request->data + 12);
            }
            break;
        case 6:
            picture = find_picture(request, get32(request->data + 4));
            if (picture != NULL) {
                set_clip(request, picture);
            }
            break;
        case 7:
            picture = find_picture(request, get32(request->data + 4));
            if (picture != NULL) {
                picture_destroy(&picture->thing);
            }
            break;
        case 8:
            request_composite(request);
            break;
        case 10:
            request_trapezoids(request);
            break;
        case 11:
        case 12:
        case 13:
            request_triangles(request);
            break;
        case 17:
        case 18:
            request_create_set(request);
            break;
        case 19:
            request_free_set(request);
            break;
        case 20:
            request_add_glyphs(request);
            break;
        case 22:
            request_free_glyphs(request);
            break;
        case 23:
        case 24:
        case 25:
            request_draw_glyphs(request);
            break;
        case 26:
            request_fill(request);
            break;
        case 27:
        case 31:
            cursor_new(request, get32(request->data + 4), PIXELS_ARROW);
            break;
        case 28:
            request_set_transform(request);
            break;
        case 29:
            request_filters(request);
            break;
        case 30:
            request_set_filter(request);
            break;
        case 33:
            request_color(request);
            break;
        default:
            request_gradient(request);
            break;
    }
}
