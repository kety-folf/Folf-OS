// Tests for drawing and for the mouse. Runs on the build machine: make test
#include "../src/impl/kernel/canvas.c"

// pretend to be the controller of the mouse
#define port_read real_port_read
#define port_write real_port_write
#include "port.h"
#undef port_read
#undef port_write
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int has_wheel = 0, rates[3];
static int answers[20], num_answers, config = 0x61, next_is, mouse_exists = 1, commands[40], num_commands;
static uint64_t now = 1000;

static void answer(int value, int from_mouse) { answers[num_answers++] = value | (from_mouse ? 0x2000 : 0); }

static uint8_t port_read(uint16_t port) {
    if (port == 0x64) return num_answers > 0 ? 1 | answers[0] >> 8 : 0;
    int value = num_answers > 0 ? answers[0] : 0;
    if (num_answers > 0) memmove(answers, answers + 1, --num_answers * sizeof(int));
    return value;
}

static void port_write(uint16_t port, uint8_t value) {
    if (port == 0x64) {
        if (value == 0xAD) config |= 0x10;
        if (value == 0xAE) config &= ~0x10;
        if (value == 0x20) answer(config, 0);
        next_is = value;
    } else if (next_is == 0x60) {
        config = value;
    } else if (next_is == 0xD4 && mouse_exists) {
        int last = num_commands > 0 ? commands[num_commands - 1] : 0;
        commands[num_commands++] = value;
        answer(0xFA, 1);
        if (last == 0xF3) { rates[0] = rates[1]; rates[1] = rates[2]; rates[2] = value; }
        if (value == 0xF2 && last != 0xF3) answer(has_wheel && rates[0] == 200 && rates[1] == 100 && rates[2] == 80 ? 3 : 0, 1);
    }
}

#include "../src/impl/x86_64/mouse.c"

bool interrupts_disable() { return false; }
void interrupts_enable() {}
uint64_t timer_ms() { return now; }

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

void* pages_alloc(uint64_t count) { return calloc(count, PAGE_SIZE); }
void pages_free(void* start, uint64_t count) { (void) count; free(start); }

// ---- Drawing ----

#define WIDTH 97
#define HEIGHT 61
#define ROW 103
static uint32_t* memory;
static uint32_t wanted[HEIGHT][WIDTH];

// The screen must be the picture, with the pointer on top, and nothing outside.
static void check_screen() {
    for (int y = 0; y < HEIGHT; y++) {
        for (int x = 0; x < ROW; x++) {
            uint32_t color = x < WIDTH ? wanted[y][x] : 0xDEADBEEF;
            int px = x - pointer_x, py = y - pointer_y;
            if (x < WIDTH && has_pointer && px >= 0 && px < shape->width && py >= 0 && py < shape->height && shape->rows[py][px] != ' ')
                color = shape->rows[py][px] == 'X' ? 0 : 0xFFFFFF;
            CHECK(memory[y * ROW + x] == color);
        }
    }
}

static int clip_x1, clip_y1, clip_x2 = WIDTH, clip_y2 = HEIGHT;
static void draw(int x, int y, uint32_t color) {
    if (x >= clip_x1 && x < clip_x2 && y >= clip_y1 && y < clip_y2) wanted[y][x] = color;
}

static int pick(int size) { return rand() % (size + 60) - 30; }

static void test_shapes() {
    for (int i = 0; i < 6; i++) {
        CHECK(shapes[i].height <= MAX_POINTER_HEIGHT);
        for (int row = 0; row < shapes[i].height; row++) CHECK((int) strlen(shapes[i].rows[row]) == shapes[i].width);
    }
}

static void test_canvas() {
    test_shapes();
    static uint8_t font[256][FONT_HEIGHT];
    memory = malloc(ROW * HEIGHT * 4); // exactly, so that the sanitizer sees anything outside
    for (int i = 0; i < ROW * HEIGHT; i++) memory[i] = 0xDEADBEEF;
    for (int i = 0; i < 256 * FONT_HEIGHT; i++) font[i / FONT_HEIGHT][i % FONT_HEIGHT] = rand();
    struct Graphics graphics = { memory, WIDTH, HEIGHT, ROW };
    CHECK(canvas_start(&graphics));
    canvas_show(0, 0, WIDTH, HEIGHT);
    check_screen();

    for (int round = 0; round < 20000; round++) {
        int x = pick(WIDTH), y = pick(HEIGHT), width = pick(WIDTH), height = pick(HEIGHT);
        uint32_t color = rand() & 0xFFFFFF;
        switch (rand() % 8) {
            case 7: {
                if (width <= 0 || height <= 0) break;
                uint32_t* pixels = malloc(width * height * 4);
                for (int i = 0; i < width * height; i++) draw(x + i % width, y + i / width, pixels[i] = rand() & 0xFFFFFF);
                canvas_picture(x, y, width, height, pixels);
                free(pixels);
                canvas_show(x, y, width, height);
                break;
            }
            case 6: {
                const uint8_t* rows = font[rand() % 256];
                width = 8 + rand() % 20; height = 16 + rand() % 40;
                canvas_big_char(x, y, width, height, rows, color, 7);
                for (int i = 0; i < height; i++) for (int j = 0; j < width; j++)
                    draw(x + j, y + i, rows[i * 16 / height] >> (7 - j * 8 / width) & 1 ? color : 7);
                canvas_show(x, y, width, height);
                break;
            }
            case 5:
                canvas_set_clip(x, y, width, height);
                clip_x1 = x < 0 ? 0 : x; clip_y1 = y < 0 ? 0 : y;
                clip_x2 = x + width > WIDTH ? WIDTH : x + width; clip_y2 = y + height > HEIGHT ? HEIGHT : y + height;
                if (rand() % 2) { canvas_set_clip(0, 0, WIDTH, HEIGHT); clip_x1 = clip_y1 = 0; clip_x2 = WIDTH; clip_y2 = HEIGHT; }
                break;
            case 0:
                canvas_fill(x, y, width, height, color);
                for (int i = 0; i < HEIGHT; i++) for (int j = 0; j < WIDTH; j++)
                    if (j >= x && j < x + width && i >= y && i < y + height) draw(j, i, color);
                canvas_show(x, y, width, height);
                break;
            case 1: {
                char text[] = { rand() % 255 + 1, rand() % 255 + 1, 0 };
                canvas_text(x, y, text, font, color, 7);
                for (int c = 0; c < 2; c++) {
                    int left = x + 8 * c;
                    for (int i = 0; i < 16; i++) for (int j = 0; j < 8; j++)
                        draw(left + j, y + i, font[(uint8_t) text[c]][i] >> (7 - j) & 1 ? color : 7);
                }
                canvas_show(x, y, 16, 16);
                break;
            }
            case 2: canvas_hide_pointer(); break;
            default: canvas_move_pointer(rand() % WIDTH, rand() % HEIGHT, rand() % 6);
        }
        if (round % 10 == 0) check_screen();
    }
    canvas_end();
    free(memory);

    graphics.width = GRAPHICS_MAX_WIDTH + 1;
    CHECK(!canvas_start(&graphics));
}

// ---- The mouse ----

static void send_packet(int x, int y, int buttons) {
    mouse_handle_byte(8 | buttons | (x < 0 ? 16 : 0) | (y < 0 ? 32 : 0));
    mouse_handle_byte(x);
    mouse_handle_byte(y);
}

static void test_mouse() {
    struct MouseChange change;

    mouse_exists = 0;
    CHECK(!mouse_start() && !(config & 0x10));
    send_packet(1, 1, 0);
    CHECK(!mouse_take_change(&change));

    mouse_exists = 1;
    answer(0x1C, 0); // a key that was just pressed
    answer(8, 1); // and a movement
    num_commands = 0;
    config = 0x61;
    CHECK(mouse_start() && config == 0x43 && commands[0] == 0xF6 && commands[num_commands - 1] == 0xF4 && rates[2] == 100 && num_answers == 0);
    CHECK(!mouse_take_change(&change));

    // everything that fits in a packet, and several before anyone looks
    for (int x = -256; x < 256; x += 5) for (int y = -256; y < 256; y += 7) {
        send_packet(x, y, 0);
        CHECK(mouse_take_change(&change) && change.x == x && change.y == -y && !change.was_clicked && !change.is_down);
    }
    send_packet(5, 5, 0); send_packet(-7, 1, 0);
    CHECK(mouse_take_change(&change) && change.x == -2 && change.y == -6 && !mouse_take_change(&change));

    // a click that is over before anyone looks
    send_packet(0, 0, 1); send_packet(0, 0, 0);
    CHECK(mouse_take_change(&change) && change.was_clicked && !change.is_down);
    send_packet(0, 0, 1);
    CHECK(mouse_take_change(&change) && change.was_clicked && change.is_down);
    send_packet(1, 0, 1);
    CHECK(mouse_take_change(&change) && !change.was_clicked && change.is_down);
    send_packet(0, 0, 2); // the right button
    CHECK(mouse_take_change(&change) && !change.was_clicked && !change.is_down && change.was_right_clicked);
    send_packet(1, 0, 2); // still down
    CHECK(mouse_take_change(&change) && !change.was_right_clicked);
    send_packet(0, 0, 0); send_packet(0, 0, 3); // both
    CHECK(mouse_take_change(&change) && change.was_clicked && change.is_down && change.was_right_clicked);
    send_packet(0, 0, 0);
    CHECK(mouse_take_change(&change) && !change.was_clicked && !change.is_down && !change.was_right_clicked);

    // too far to fit: the numbers mean nothing
    send_packet(100, 100, 0x40);
    CHECK(mouse_take_change(&change) && change.x == 0 && change.y == 0);

    // a lost byte only matters until the mouse rests
    mouse_handle_byte(8); mouse_handle_byte(3);
    now += 100;
    send_packet(4, 0, 0);
    CHECK(mouse_take_change(&change) && change.x == 4 && change.y == 0);

    // another one with USB: both can hold a button
    send_packet(0, 0, 1); mouse_move(MOUSE_USB, 3, 2, 1);
    CHECK(mouse_take_change(&change) && change.x == 3 && change.y == 2 && change.was_clicked && change.is_down);
    send_packet(0, 0, 0);
    CHECK(mouse_take_change(&change) && !change.was_clicked && change.is_down);
    mouse_move(MOUSE_USB, 0, 0, 2);
    CHECK(mouse_take_change(&change) && change.was_right_clicked && !change.is_down);
    mouse_move(MOUSE_USB, 0, 0, 0);
    CHECK(mouse_take_change(&change));

    mouse_stop();
    CHECK(commands[num_commands - 1] == 0xF5);
    mouse_move(MOUSE_USB, 3, 2, 1);
    send_packet(1, 1, 0);
    CHECK(!mouse_take_change(&change));

    // one with a wheel, which sends 4 bytes
    has_wheel = 1;
    CHECK(mouse_start() && packet_size == 4);
    send_packet(3, 0, 0); CHECK(!mouse_take_change(&change)); mouse_handle_byte(1);
    CHECK(mouse_take_change(&change) && change.x == 3 && change.wheel == 1);
    send_packet(0, 0, 0); mouse_handle_byte(0xFF); send_packet(0, 0, 0); mouse_handle_byte(0xFE);
    CHECK(mouse_take_change(&change) && change.wheel == -3 && change.x == 0);
    send_packet(1, 0, 0); mouse_handle_byte(0);
    CHECK(mouse_take_change(&change) && change.wheel == 0);
    mouse_stop(); mouse_turn(5); has_wheel = 0;
    CHECK(mouse_start() && packet_size == 3 && !mouse_take_change(&change));
    mouse_stop();

    // only one with USB
    mouse_exists = 0;
    mouse_count_others(1);
    CHECK(mouse_start());
    mouse_move(MOUSE_USB, 7, 0, 0);
    CHECK(mouse_take_change(&change) && change.x == 7);
    mouse_count_others(-1);
    mouse_stop();
}

int main() {
    test_canvas();
    test_mouse();
    printf("desktop: all tests passed\n");
    return 0;
}
