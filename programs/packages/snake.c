#include "game.h"

// Snake: eat apples, grow, and don't hit the wall or yourself.

#define WIDTH TILES_WIDTH // row 0 is for the score
#define HEIGHT TILES_HEIGHT
#define MAX_LENGTH ((WIDTH - 2) * (HEIGHT - 3))
#define START_LENGTH 4
#define START_TIME 130 // ms for each step
#define MIN_TIME 55
#define MAX_TURNS 3

enum Tile {
    BRICK = 128,
    BODY = 130,
    APPLE = 132,
    BLOCK = 134,
    HEAD = 136, // and one for each direction
};

enum Direction { RIGHT, DOWN, LEFT, UP };

static const char brick_picture[] =
    "###############."
    "###############."
    "###############."
    "................"
    "#######.########"
    "#######.########"
    "#######.########"
    "................"
    "###############."
    "###############."
    "###############."
    "................"
    "#######.########"
    "#######.########"
    "#######.########"
    "................";

static const char body_picture[] =
    "................"
    "...##########..."
    "..############.."
    ".##############."
    ".#####.##.#####."
    ".####.####.####."
    ".###.######.###."
    ".##.########.##."
    ".##.########.##."
    ".###.######.###."
    ".####.####.####."
    ".#####.##.#####."
    ".##############."
    "..############.."
    "...##########..."
    "................";

static const char apple_picture[] =
    ".........##....."
    "........##......"
    "........#......."
    "...####.#.####.."
    "..############.."
    ".##############."
    ".##..##########."
    ".#..###########."
    ".#.############."
    ".##############."
    ".##############."
    "..############.."
    "..############.."
    "...##########..."
    "....###..###...."
    "................";

static const char block_picture[] =
    "################"
    "################"
    "##............##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##.##########.##"
    "##............##"
    "################"
    "################";

// looking to the right; the others are made from this
static const char head_picture[] =
    "................"
    "..########......"
    ".###########...."
    ".#####...####..."
    ".####.....####.."
    ".####..#..#####."
    ".#####...######."
    ".###############"
    ".###############"
    ".#####...######."
    ".####..#..#####."
    ".####.....####.."
    ".#####...####..."
    ".###########...."
    "..########......"
    "................";

static const char* const title[] = {
    "#### #   #  ##  #  # ####",
    "#    ##  # #  # # #  #   ",
    "#### # # # #### ##   ### ",
    "   # #  ## #  # # #  #   ",
    "#### #   # #  # #  # ####",
};

struct Place {
    int x;
    int y;
};

static struct Place snake[MAX_LENGTH]; // the head is at the start
static int length;
static enum Direction direction;
static struct Place apple;
static int score;
static int best = 0;

static enum Direction turns[MAX_TURNS]; // pressed, but not done yet
static int num_turns;

static void make_tiles() {
    char picture[TILE_SIZE * TILE_SIZE + 1] = { 0 };

    make_tile(BRICK, brick_picture);
    make_tile(BODY, body_picture);
    make_tile(APPLE, apple_picture);
    make_tile(BLOCK, block_picture);

    for (int i = 0; i < 4; i++) {
        for (int y = 0; y < TILE_SIZE; y++) {
            for (int x = 0; x < TILE_SIZE; x++) {
                int forward = i == RIGHT ? x : i == LEFT ? 15 - x : i == DOWN ? y : 15 - y;
                int side = i == RIGHT || i == LEFT ? y : x;

                picture[y * TILE_SIZE + x] = head_picture[side * TILE_SIZE + forward];
            }
        }
        make_tile(HEAD + 2 * i, picture);
    }
}

static bool is_snake(struct Place place, int count) {
    for (int i = 0; i < count; i++) {
        if (snake[i].x == place.x && snake[i].y == place.y) {
            return true;
        }
    }
    return false;
}

static void place_apple() {
    if (length == MAX_LENGTH) {
        return; // no room left
    }
    do {
        apple.x = 1 + random_number(WIDTH - 2);
        apple.y = 2 + random_number(HEIGHT - 3);
    } while (is_snake(apple, length));
}

static void start_game() {
    length = START_LENGTH;
    direction = RIGHT;
    num_turns = 0;
    score = 0;
    for (int i = 0; i < length; i++) {
        snake[i] = (struct Place) { WIDTH / 2 - i, HEIGHT / 2 };
    }
    place_apple();
}

static void draw_field() {
    draw_clear(BLACK);
    for (int x = 0; x < WIDTH; x++) {
        draw_tile(x, 1, BRICK, BROWN, DARK_GRAY);
        draw_tile(x, HEIGHT - 1, BRICK, BROWN, DARK_GRAY);
    }
    for (int y = 1; y < HEIGHT; y++) {
        draw_tile(0, y, BRICK, BROWN, DARK_GRAY);
        draw_tile(WIDTH - 1, y, BRICK, BROWN, DARK_GRAY);
    }
}

static void draw_game(bool is_dead) {
    draw_field();
    draw_text(2, 0, "SCORE", LIGHT_GRAY, BLACK);
    draw_number(8, 0, score, WHITE, BLACK);
    draw_text(66, 0, "BEST", LIGHT_GRAY, BLACK);
    draw_number(71, 0, best, WHITE, BLACK);

    if (length < MAX_LENGTH) {
        draw_tile(apple.x, apple.y, APPLE, LIGHT_RED, BLACK);
    }
    for (int i = length - 1; i > 0; i--) {
        draw_tile(snake[i].x, snake[i].y, BODY, is_dead ? DARK_GRAY : i % 2 == 0 ? GREEN : LIGHT_GREEN, BLACK);
    }
    draw_tile(snake[0].x, snake[0].y, HEAD + 2 * direction, is_dead ? LIGHT_RED : YELLOW, BLACK);
}

static void draw_middle(int y, const char* text, enum Color color, enum Color background) {
    draw_text((SCREEN_WIDTH - (int) strlen(text)) / 2, y, text, color, background);
}

static void draw_box(const char* first, const char* second) {
    for (int y = 10; y <= 14; y++) {
        for (int x = 20; x < 60; x++) {
            draw_char(x, y, ' ', WHITE, BLUE);
        }
    }
    draw_middle(11, first, YELLOW, BLUE);
    draw_middle(13, second, WHITE, BLUE);
}

static void draw_title() {
    draw_field();
    for (int y = 0; y < 5; y++) {
        for (int x = 0; title[y][x] != '\0'; x++) {
            if (title[y][x] == '#') {
                draw_tile(7 + x, 5 + y, BLOCK, LIGHT_GREEN, GREEN);
            }
        }
    }
    for (int i = 0; i < 6; i++) {
        draw_tile(14 + i, 12, BODY, i % 2 == 0 ? GREEN : LIGHT_GREEN, BLACK);
    }
    draw_tile(20, 12, HEAD + 2 * RIGHT, YELLOW, BLACK);
    draw_tile(24, 12, APPLE, LIGHT_RED, BLACK);

    draw_middle(15, "Steer with the arrow keys or W, A, S and D", WHITE, BLACK);
    draw_middle(17, "P pauses, Esc quits", LIGHT_GRAY, BLACK);
    draw_middle(20, "Press Enter to start", YELLOW, BLACK);
}

// Wait for Enter. False if the player wants to quit.
static bool wait_for_enter() {
    while (1) {
        int key = next_key();

        if (key == '\n' || key == ' ') {
            return true;
        }
        if (key == KEY_ESCAPE) {
            return false;
        }
        sleep_ms(10);
        screen_show(); // waits here when paused with Ctrl+Z
    }
}

static void turn(enum Direction wanted) {
    enum Direction last = num_turns > 0 ? turns[num_turns - 1] : direction;

    // not back into yourself
    if (num_turns < MAX_TURNS && wanted % 2 != last % 2) {
        turns[num_turns++] = wanted;
    }
}

// Handle keys until it is time for the next step. False to quit.
static bool handle_keys(uint64_t step_end) {
    while (time_ms() < step_end) {
        switch (next_key()) {
            case KEY_RIGHT: case 'd': turn(RIGHT); break;
            case KEY_DOWN: case 's': turn(DOWN); break;
            case KEY_LEFT: case 'a': turn(LEFT); break;
            case KEY_UP: case 'w': turn(UP); break;
            case KEY_ESCAPE: return false;
            case 'p':
                draw_box("PAUSED", "Press Enter to continue");
                screen_show();
                if (!wait_for_enter()) {
                    return false;
                }
                draw_game(false);
                screen_show();
                break;
        }
        sleep_ms(2);
    }
    return true;
}

// Move one tile. False if the snake hit something.
static bool step() {
    static const struct Place moves[] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };

    if (num_turns > 0) {
        direction = turns[0];
        num_turns--;
        memmove(turns, turns + 1, num_turns * sizeof(turns[0]));
    }

    struct Place next = { snake[0].x + moves[direction].x, snake[0].y + moves[direction].y };
    bool is_eating = next.x == apple.x && next.y == apple.y;

    // the end of the tail moves away, unless the snake grows
    if (next.x == 0 || next.x == WIDTH - 1 || next.y == 1 || next.y == HEIGHT - 1
        || is_snake(next, is_eating ? length : length - 1)) {
        return false;
    }

    if (is_eating) {
        length++;
    }
    memmove(snake + 1, snake, (length - 1) * sizeof(snake[0]));
    snake[0] = next;
    if (is_eating) {
        score += 10;
        if (score > best) {
            best = score;
        }
        beep(880, 40);
        place_apple();
    }
    return true;
}

// Play until the end. False to quit.
static bool play() {
    start_game();
    while (1) {
        draw_game(false);
        screen_show();

        int time = START_TIME - 2 * (length - START_LENGTH);
        if (!handle_keys(time_ms() + (time > MIN_TIME ? time : MIN_TIME))) {
            return false;
        }
        if (!step()) {
            beep(140, 400);
            draw_game(true);
            draw_box("GAME OVER", "Enter: play again   Esc: quit");
            break;
        }
        if (length == MAX_LENGTH) {
            draw_game(false);
            draw_box("YOU WIN! The snake can't get any longer", "Enter: play again   Esc: quit");
            break;
        }
    }
    screen_show();
    sleep_ms(400); // don't start again by accident
    while (next_key() != 0) {
    }
    return wait_for_enter();
}

int main() {
    make_tiles();
    draw_title();
    if (!screen_show()) {
        print("Snake needs a newer version of Folf-OS.\n");
        return 1;
    }

    if (wait_for_enter()) {
        while (play()) {
        }
    }
    screen_close();
    if (best > 0) {
        print("Your best score: ");
        print_number(best);
        print("\n");
    }
    return 0;
}
