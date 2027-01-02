#include "x.h"

// Lines and filled shapes. A pixel belongs to a shape if the point at its number is inside,
// or on the left or upper edge. So shapes next to each other never share pixels.

// ---- Filling ----

struct Edge {
    int x; // at the top
    int top;
    int bottom;
    int64_t width; // from top to bottom
    int direction;
    int now; // x in the row that is drawn
};

static struct Edge* edges;
static int num_edges;
static int room_edges;

static void add_edge(struct Spot a, struct Spot b, int direction) {
    if (a.y == b.y) {
        return;
    }
    if (a.y > b.y) {
        struct Spot c = a;
        a = b;
        b = c;
        direction = -direction;
    }
    if (num_edges == room_edges) {
        room_edges = room_edges == 0 ? 256 : room_edges * 2;
        edges = x_resize(edges, room_edges * sizeof(struct Edge));
        if (edges == NULL) {
            exit(1);
        }
    }
    edges[num_edges++] = (struct Edge) { a.x, a.y, b.y, (int64_t) b.x - a.x, direction, 0 };
}

void shape_add(const struct Spot* spots, int count) {
    for (int i = 0; i < count; i++) {
        add_edge(spots[i], spots[i + 1 == count ? 0 : i + 1], 1);
    }
}

// All pieces go around in the same direction, so together they never make a hole.
void shape_add_piece(const struct Spot* spots, int count) {
    int64_t size = 0;

    for (int i = 0; i < count; i++) {
        struct Spot next = spots[i + 1 == count ? 0 : i + 1];

        size += (int64_t) spots[i].x * next.y - (int64_t) next.x * spots[i].y;
    }
    for (int i = 0; i < count; i++) {
        add_edge(spots[i], spots[i + 1 == count ? 0 : i + 1], size < 0 ? -1 : 1);
    }
}

static int round_up(int value) {
    return value >= 0 ? (value + 255) / 256 : -(-value / 256);
}

static void sort_edges() {
    for (int gap = num_edges / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < num_edges; i++) {
            struct Edge edge = edges[i];
            int place = i;

            for (; place >= gap && edges[place - gap].top > edge.top; place -= gap) {
                edges[place] = edges[place - gap];
            }
            edges[place] = edge;
        }
    }
}

void shape_fill(const struct Target* target, const struct GC* gc, bool is_winding) {
    static int* active; // edges that reach this row, from left to right
    static int room;
    struct Box around = region_around(&target->region);
    int num_active = 0;
    int next = 0;

    sort_edges();
    if (room < num_edges) {
        room = num_edges + 256;
        x_free(active);
        active = x_need(room * sizeof(*active));
    }
    for (int y = num_edges == 0 ? 0 : bigger(round_up(edges[0].top), around.top); y < around.bottom && (next < num_edges || num_active > 0); y++) {
        int count = 0;

        if (num_active == 0 && round_up(edges[next].top) > y) {
            y = round_up(edges[next].top);
        }
        while (next < num_edges && edges[next].top <= y * 256) {
            active[num_active++] = next++;
        }
        for (int i = 0; i < num_active; i++) {
            struct Edge* edge = &edges[active[i]];
            int number = active[i];

            if (edge->bottom <= y * 256) {
                continue;
            }
            edge->now = round_up(edge->x + edge->width * (y * 256 - edge->top) / (edge->bottom - edge->top));
            // their order is almost the same as in the last row
            int place = count++;
            for (; place > 0 && edges[active[place - 1]].now > edge->now; place--) {
                active[place] = active[place - 1];
            }
            active[place] = number;
        }
        num_active = count;
        int inside = 0;
        for (int i = 0; i + 1 < count && y < around.bottom; i++) {
            int left = edges[active[i]].now;
            int right = edges[active[i + 1]].now;

            inside += edges[active[i]].direction;
            if ((is_winding ? inside != 0 : i % 2 == 0) && right > left) {
                draw_box(target, gc, (struct Box) { left, y, right, y + 1 });
            }
        }
    }
    num_edges = 0;
}

// ---- Curves ----

static double find_sine(double angle) { // between -pi and pi
    double result = angle;
    double part = angle;

    for (int i = 2; i < 24; i += 2) {
        part *= -angle * angle / (i * (i + 1));
        result += part;
    }
    return result;
}

static struct Spot find_spot(double x, double y, double width, double height, double angle) {
    const double pi = 3.14159265358979;

    while (angle > pi) {
        angle -= 2 * pi;
    }
    while (angle < -pi) {
        angle += 2 * pi;
    }
    double quarter = angle + pi / 2 > pi ? angle - 3 * pi / 2 : angle + pi / 2;
    double spot_x = (x + width * find_sine(quarter)) * 256;
    double spot_y = (y - height * find_sine(angle)) * 256;

    return (struct Spot) { spot_x < 0 ? spot_x - 0.5 : spot_x + 0.5, spot_y < 0 ? spot_y - 0.5 : spot_y + 0.5 };
}

int arc_spots(int x, int y, int width, int height, int start, int length, struct Spot* spots) {
    const double step = 3.14159265358979 / (180 * 64);
    int count;

    length = length > 360 * 64 ? 360 * 64 : length < -360 * 64 ? -360 * 64 : length;
    count = (int64_t) (width + height + 16) * 2 * (length < 0 ? -length : length) / (360 * 64) + 2;
    count = count > MOST_ARC_SPOTS - 2 ? MOST_ARC_SPOTS - 2 : count;
    for (int i = 0; i <= count; i++) {
        spots[i] = find_spot(x + width / 2.0, y + height / 2.0, width / 2.0, height / 2.0, (start + (double) length * i / count) * step);
    }
    return count + 1;
}

// ---- Lines ----

double shape_root(double value) {
    double result;

    __asm__ ("sqrtsd %1, %0" : "=x"(result) : "x"(value));
    return result;
}

static int to_pixel(int value) {
    return value >= 0 ? (value + 128) / 256 : -((-value + 127) / 256);
}

// One pixel wide. The last one is left out if another line starts there.
static void draw_thin(const struct Target* target, const struct GC* gc, struct Spot from, struct Spot to, bool has_last) {
    int x = to_pixel(from.x);
    int y = to_pixel(from.y);
    int end_x = to_pixel(to.x);
    int end_y = to_pixel(to.y);
    int width = end_x > x ? end_x - x : x - end_x;
    int height = end_y > y ? end_y - y : y - end_y;
    int step_x = end_x > x ? 1 : -1;
    int step_y = end_y > y ? 1 : -1;

    if (height == 0 || width == 0) {
        // all at once. Without the last one, there can be nothing left.
        int last_x = has_last || width == 0 ? end_x : end_x - step_x;
        int last_y = has_last || height == 0 ? end_y : end_y - step_y;

        if (has_last || width != 0 || height != 0) {
            draw_box(target, gc, (struct Box) { smaller(x, last_x), smaller(y, last_y), bigger(x, last_x) + 1, bigger(y, last_y) + 1 });
        }
        return;
    }
    struct Box around = region_around(&target->region);
    if (bigger(x, end_x) < around.left || smaller(x, end_x) >= around.right || bigger(y, end_y) < around.top || smaller(y, end_y) >= around.bottom) {
        return;
    }
    int rest = (width > height ? width : height) / 2;
    int count = (width > height ? width : height) + (has_last ? 1 : 0);
    int start = x;
    for (int i = 0; i < count; i++) {
        bool is_end = i == count - 1;
        int row = y;
        int column = x;

        if (width > height) {
            x += step_x;
            rest -= height;
            if (rest < 0) {
                rest += width;
                y += step_y;
            }
            if (y != row || is_end) {
                draw_box(target, gc, (struct Box) { smaller(start, column), row, bigger(start, column) + 1, row + 1 });
                start = x;
            }
        } else {
            draw_box(target, gc, (struct Box) { x, y, x + 1, y + 1 });
            y += step_y;
            rest -= width;
            if (rest < 0) {
                rest += height;
                x += step_x;
            }
        }
    }
}

static void add_circle(struct Spot middle, int width) {
    static struct Spot spots[MOST_ARC_SPOTS];
    int count = arc_spots(0, 0, width, width, 0, 360 * 64, spots);

    for (int i = 0; i < count; i++) {
        spots[i].x += middle.x - width * 128;
        spots[i].y += middle.y - width * 128;
    }
    shape_add_piece(spots, count - 1);
}

struct Direction {
    double x; // the length is 1
    double y;
};

static bool find_direction(struct Spot from, struct Spot to, struct Direction* direction) {
    double x = to.x - from.x;
    double y = to.y - from.y;
    double length = shape_root(x * x + y * y);

    if (length == 0) {
        return false;
    }
    *direction = (struct Direction) { x / length, y / length };
    return true;
}

static struct Spot move_spot(struct Spot spot, double x, double y) {
    return (struct Spot) { spot.x + (x < 0 ? (int) (x - 0.5) : (int) (x + 0.5)), spot.y + (y < 0 ? (int) (y - 0.5) : (int) (y + 0.5)) };
}

// Fill the corner between two wide lines.
static void add_join(const struct GC* gc, struct Spot spot, struct Direction in, struct Direction out, double half) {
    double turn = in.x * out.y - in.y * out.x;
    double same = in.x * out.x + in.y * out.y;
    double side = turn > 0 ? half : -half;

    // a curve has many corners, which are hardly any
    if (gc->join == 1 && same < 0.95) {
        add_circle(spot, gc->line_width);
        return;
    }
    if (turn == 0) {
        return;
    }
    struct Spot corners[4] = { spot, move_spot(spot, in.y * side, -in.x * side), { 0, 0 }, move_spot(spot, out.y * side, -out.x * side) };
    // a sharp corner is cut off, as it would be far away
    if (gc->join <= 1 && same > -0.98) {
        double length = side / (1 + same);

        corners[2] = move_spot(spot, (in.y + out.y) * length, -(in.x + out.x) * length);
        shape_add_piece(corners, 4);
    } else {
        corners[2] = corners[3];
        shape_add_piece(corners, 3);
    }
}

static void draw_wide(const struct Target* target, const struct GC* gc, const struct Spot* spots, int count, bool is_closed) {
    double half = gc->line_width * 128.0;
    struct Direction first = { 1, 0 };
    struct Direction last = { 1, 0 };
    bool has_last = false;

    for (int i = 0; i < count - (is_closed ? 0 : 1); i++) {
        struct Spot from = spots[i];
        struct Spot to = spots[i + 1 == count ? 0 : i + 1];
        struct Direction direction;

        if (!find_direction(from, to, &direction)) {
            continue;
        }
        if (has_last) {
            add_join(gc, from, last, direction, half);
        } else {
            first = direction;
        }
        has_last = true;
        last = direction;
        double start = gc->cap == 3 && !is_closed && i == 0 ? half : 0;
        double end = gc->cap == 3 && !is_closed && i == count - 2 ? half : 0;
        struct Spot corners[4] = {
            move_spot(from, direction.y * half - direction.x * start, -direction.x * half - direction.y * start),
            move_spot(to, direction.y * half + direction.x * end, -direction.x * half + direction.y * end),
            move_spot(to, -direction.y * half + direction.x * end, direction.x * half + direction.y * end),
            move_spot(from, -direction.y * half - direction.x * start, direction.x * half - direction.y * start),
        };
        shape_add_piece(corners, 4);
    }
    if (is_closed && has_last) {
        add_join(gc, spots[0], last, first, half);
    } else if (gc->cap == 2) {
        add_circle(spots[0], gc->line_width);
        add_circle(spots[count - 1], gc->line_width);
    } else if (!has_last && gc->cap == 3) {
        int side = gc->line_width * 128;
        struct Spot corners[4] = { { spots[0].x - side, spots[0].y - side }, { spots[0].x + side, spots[0].y - side },
            { spots[0].x + side, spots[0].y + side }, { spots[0].x - side, spots[0].y + side } };
        shape_add_piece(corners, 4);
    }
    shape_fill(target, gc, true);
}

static void draw_solid(const struct Target* target, const struct GC* gc, const struct Spot* spots, int count, bool is_closed) {
    if (gc->line_width > 1) {
        draw_wide(target, gc, spots, count, is_closed);
        return;
    }
    if (count == 1) {
        draw_thin(target, gc, spots[0], spots[0], true);
    }
    for (int i = 0; i < count - (is_closed ? 0 : 1); i++) {
        bool is_last = !is_closed && i == count - 2;

        draw_thin(target, gc, spots[i], spots[i + 1 == count ? 0 : i + 1], is_last && gc->cap != 0);
    }
}

void draw_line(const struct Target* target, const struct GC* gc, const struct Spot* spots, int count, bool is_closed) {
    if (count == 0 || target->region.count == 0) {
        return;
    }
    if (gc->line_style == 0) {
        draw_solid(target, gc, spots, count, is_closed);
        return;
    }

    // cut it into dashes. With style 2, those in between have the other color.
    struct GC other = *gc;
    int number = 0;
    int total = gc->dash_count * (gc->dash_count % 2 + 1);
    int offset = gc->dash_offset;
    int whole = 0;
    other.color = gc->background;
    for (int i = 0; i < total; i++) {
        whole += gc->dashes[i % gc->dash_count];
    }
    offset %= whole;
    while (offset >= gc->dashes[number % gc->dash_count]) {
        offset -= gc->dashes[number++ % gc->dash_count];
    }
    double left = gc->dashes[number % gc->dash_count] - offset;
    for (int i = 0; i < count - (is_closed ? 0 : 1); i++) {
        struct Spot from = spots[i];
        struct Spot to = spots[i + 1 == count ? 0 : i + 1];
        double x = (to.x - from.x) / 256.0;
        double y = (to.y - from.y) / 256.0;
        double length = shape_root(x * x + y * y);
        double done = 0;

        if (length > 20000) {
            continue; // nobody could see all of that
        }
        while (done < length) {
            double end = done + left < length ? done + left : length;
            struct Spot part[2] = { move_spot(from, x * 256 * done / length, y * 256 * done / length), move_spot(from, x * 256 * end / length, y * 256 * end / length) };

            if (number % 2 == 0 || gc->line_style == 2) {
                const struct GC* used = number % 2 == 0 ? gc : &other;

                if (gc->line_width > 1) {
                    draw_wide(target, used, part, 2, false);
                } else {
                    draw_thin(target, used, part[0], part[1], false);
                }
            }
            left -= end - done;
            done = end;
            if (left <= 0.0001) {
                number = (number + 1) % total;
                left = gc->dashes[number % gc->dash_count];
            }
        }
    }
}
