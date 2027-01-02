#include "canvas.h"
#include "pages.h"

#include <stddef.h>


// The mouse pointers: X is black, O is white
#define MAX_POINTER_HEIGHT 19
struct Shape {
    int width;
    int height;
    int point_x; // the place it points at
    int point_y;
    const char* rows[MAX_POINTER_HEIGHT];
};
static const struct Shape shapes[] = {
    [POINTER_ARROW] = { 12, 19, 0, 0, {
        "X           ",
        "XX          ",
        "XOX         ",
        "XOOX        ",
        "XOOOX       ",
        "XOOOOX      ",
        "XOOOOOX     ",
        "XOOOOOOX    ",
        "XOOOOOOOX   ",
        "XOOOOOOOOX  ",
        "XOOOOOOOOOX ",
        "XOOOOOOXXXXX",
        "XOOOXOOX    ",
        "XOOXXOOX    ",
        "XOX  XOOX   ",
        "XX   XOOX   ",
        "X     XOOX  ",
        "      XOOX  ",
        "       XX   ",
    } },
    [POINTER_LEFT_RIGHT] = { 17, 9, 8, 4, {
        "    X       X    ",
        "   XX       XX   ",
        "  XOX       XOX  ",
        " XOOXXXXXXXXXOOX ",
        "XOOOOOOOOOOOOOOOX",
        " XOOXXXXXXXXXOOX ",
        "  XOX       XOX  ",
        "   XX       XX   ",
        "    X       X    ",
    } },
    [POINTER_UP_DOWN] = { 9, 17, 4, 8, {
        "    X    ",
        "   XOX   ",
        "  XOOOX  ",
        " XOOOOOX ",
        "XXXXOXXXX",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "XXXXOXXXX",
        " XOOOOOX ",
        "  XOOOX  ",
        "   XOX   ",
        "    X    ",
    } },
    [POINTER_FALLING] = { 13, 13, 6, 6, {
        "XXXXXXX      ",
        "XOOOOX       ",
        "XOOOX        ",
        "XOOOOX       ",
        "XOXOOOX      ",
        "XX XOOOX     ",
        "X   XOOOX   X",
        "     XOOOX XX",
        "      XOOOXOX",
        "       XOOOOX",
        "        XOOOX",
        "       XOOOOX",
        "      XXXXXXX",
    } },
    [POINTER_RISING] = { 13, 13, 6, 6, {
        "      XXXXXXX",
        "       XOOOOX",
        "        XOOOX",
        "       XOOOOX",
        "      XOOOXOX",
        "     XOOOX XX",
        "X   XOOOX   X",
        "XX XOOOX     ",
        "XOXOOOX      ",
        "XOOOOX       ",
        "XOOOX        ",
        "XOOOOX       ",
        "XXXXXXX      ",
    } },
    [POINTER_FILES] = { 23, 19, 0, 0, {
        "X                      ",
        "XX                     ",
        "XOX                    ",
        "XOOX                   ",
        "XOOOX                  ",
        "XOOOOX                 ",
        "XOOOOOX                ",
        "XOOOOOOX               ",
        "XOOOOOOOX              ",
        "XOOOOOOOOX   XXXXXXX   ",
        "XOOOOOOOOOX  XOOOOXX   ",
        "XOOOOOOXXXXX XOOOOXOX  ",
        "XOOOXOOX     XOOOOXXXX ",
        "XOOXXOOX     XOOOOOOOX ",
        "XOX  XOOX    XOXXXXXOX ",
        "XX   XOOX    XOOOOOOOX ",
        "X     XOOX   XOXXXXXOX ",
        "      XOOX   XOOOOOOOX ",
        "       XX    XXXXXXXXX ",
    } },
    [POINTER_TEXT] = { 9, 16, 4, 8, {
        "XXXX XXXX",
        "XOOOXOOOX",
        "XXXXOXXXX",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "   XOX   ",
        "XXXXOXXXX",
        "XOOOXOOOX",
        "XXXX XXXX",
    } },
};

static struct Graphics screen;
static uint32_t* picture = NULL;
static int clip_left; // only draw inside these
static int clip_top;
static int clip_right;
static int clip_bottom;
static bool has_pointer;
static const struct Shape* shape = &shapes[POINTER_ARROW];
static int pointer_x; // its left top corner
static int pointer_y;

static uint64_t count_pages() {
    return ((uint64_t) screen.width * screen.height * sizeof(uint32_t) + PAGE_SIZE - 1) / PAGE_SIZE;
}

bool canvas_start(const struct Graphics* graphics) {
    if (graphics->width > GRAPHICS_MAX_WIDTH) {
        return false;
    }
    screen = *graphics;
    has_pointer = false;
    shape = &shapes[POINTER_ARROW];
    picture = pages_alloc(count_pages());
    canvas_set_clip(0, 0, screen.width, screen.height);
    return picture != NULL;
}

void canvas_end() {
    pages_free(picture, count_pages());
    picture = NULL;
}

int canvas_width() {
    return screen.width;
}

int canvas_height() {
    return screen.height;
}

// The CPU has fast instructions for whole pixels too.
static void fill_pixels(uint32_t* to, uint32_t color, uint64_t count) {
    __asm__ volatile ("rep stosl" : "+D"(to), "+c"(count) : "a"(color) : "memory");
}

static void copy_pixels(uint32_t* to, const uint32_t* from, uint64_t count) {
    __asm__ volatile ("rep movsl" : "+D"(to), "+S"(from), "+c"(count) : : "memory");
}

// Leave out what is outside the screen. False if nothing is left.
static bool clip(int* x, int* y, int* width, int* height) {
    if (*x < 0) {
        *width += *x;
        *x = 0;
    }
    if (*y < 0) {
        *height += *y;
        *y = 0;
    }
    if (*width > (int) screen.width - *x) {
        *width = (int) screen.width - *x;
    }
    if (*height > (int) screen.height - *y) {
        *height = (int) screen.height - *y;
    }
    return *width > 0 && *height > 0;
}

void canvas_set_clip(int x, int y, int width, int height) {
    if (!clip(&x, &y, &width, &height)) {
        width = 0;
        height = 0;
    }
    clip_left = x;
    clip_top = y;
    clip_right = x + width;
    clip_bottom = y + height;
}

void canvas_fill(int x, int y, int width, int height, uint32_t color) {
    int right = x + width < clip_right ? x + width : clip_right;
    int bottom = y + height < clip_bottom ? y + height : clip_bottom;

    x = x > clip_left ? x : clip_left;
    y = y > clip_top ? y : clip_top;
    width = right - x;
    height = bottom - y;
    if (width <= 0 || height <= 0) {
        return;
    }
    for (int row = y; row < y + height; row++) {
        fill_pixels(&picture[(uint64_t) row * screen.width + x], color, width);
    }
}

void canvas_picture(int x, int y, int width, int height, const uint32_t* pixels) {
    int left = x > clip_left ? x : clip_left;
    int top = y > clip_top ? y : clip_top;
    int right = x + width < clip_right ? x + width : clip_right;
    int bottom = y + height < clip_bottom ? y + height : clip_bottom;

    for (int row = top; row < bottom && left < right; row++) {
        copy_pixels(&picture[(uint64_t) row * screen.width + left], &pixels[(uint64_t) (row - y) * width + left - x], right - left);
    }
}

void canvas_char(int x, int y, const uint8_t rows[FONT_HEIGHT], uint32_t color, uint32_t background) {
    int first = clip_left > x ? clip_left - x : 0;
    int last = clip_right < x + FONT_WIDTH ? clip_right - x : FONT_WIDTH;

    for (int row = 0; row < FONT_HEIGHT; row++) {
        if (y + row < clip_top || y + row >= clip_bottom) {
            continue;
        }

        uint32_t* pixels = &picture[(int64_t) (y + row) * screen.width];
        uint8_t bits = rows[row];
        for (int column = first; column < last; column++) {
            pixels[x + column] = bits & 0x80 >> column ? color : background;
        }
    }
}

void canvas_big_char(int x, int y, int width, int height, const uint8_t rows[FONT_HEIGHT], uint32_t color, uint32_t background) {
    int left = x > clip_left ? x : clip_left;
    int top = y > clip_top ? y : clip_top;
    int right = x + width < clip_right ? x + width : clip_right;
    int bottom = y + height < clip_bottom ? y + height : clip_bottom;

    for (int row = top; row < bottom; row++) {
        uint32_t* pixels = &picture[(int64_t) row * screen.width];
        uint8_t bits = rows[(row - y) * FONT_HEIGHT / height];

        for (int column = left; column < right; column++) {
            pixels[column] = bits & 0x80 >> (column - x) * FONT_WIDTH / width ? color : background;
        }
    }
}

void canvas_text(int x, int y, const char* text, Font font, uint32_t color, uint32_t background) {
    for (; *text != '\0'; text++) {
        canvas_char(x, y, font[(uint8_t) *text], color, background);
        x += FONT_WIDTH;
    }
}

// Put the pointer's pixels over a row that is about to be shown.
static void add_pointer(uint32_t* pixels, int x, int y, int width) {
    const char* row = shape->rows[y - pointer_y];

    for (int i = 0; i < shape->width; i++) {
        int place = pointer_x + i - x;
        if (place >= 0 && place < width && row[i] != ' ') {
            pixels[place] = row[i] == 'X' ? 0x000000 : 0xFFFFFF;
        }
    }
}

void canvas_text_only(int x, int y, const char* text, Font font, uint32_t color) {
    for (; *text != '\0'; text++) {
        for (int i = 0; i < FONT_WIDTH * FONT_HEIGHT; i++) {
            if (font[(uint8_t) *text][i / FONT_WIDTH] & (0x80 >> i % FONT_WIDTH)) {
                canvas_fill(x + i % FONT_WIDTH, y + i / FONT_WIDTH, 1, 1, color);
            }
        }
        x += FONT_WIDTH;
    }
}

void canvas_show(int x, int y, int width, int height) {
    static uint32_t pixels[GRAPHICS_MAX_WIDTH];

    if (!clip(&x, &y, &width, &height)) {
        return;
    }
    for (int row = y; row < y + height; row++) {
        const uint32_t* from = &picture[(uint64_t) row * screen.width + x];

        if (has_pointer && row >= pointer_y && row < pointer_y + shape->height) {
            copy_pixels(pixels, from, width);
            add_pointer(pixels, x, row, width);
            from = pixels;
        }
        copy_pixels(&screen.memory[(uint64_t) row * screen.row_length + x], from, width);
    }
}

void canvas_hide_pointer() {
    if (has_pointer) {
        has_pointer = false;
        canvas_show(pointer_x, pointer_y, shape->width, shape->height);
    }
}

void canvas_move_pointer(int x, int y, enum PointerShape new_shape) {
    int old_x = pointer_x;
    int old_y = pointer_y;
    const struct Shape* old_shape = shape;
    bool had_pointer = has_pointer;

    // the new one first, so that it is never completely gone
    shape = &shapes[new_shape];
    pointer_x = x - shape->point_x;
    pointer_y = y - shape->point_y;
    has_pointer = true;
    canvas_show(pointer_x, pointer_y, shape->width, shape->height);
    if (had_pointer) {
        canvas_show(old_x, old_y, old_shape->width, old_shape->height);
    }
}
