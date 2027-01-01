#include "background.h"
#include "folder.h"
#include "room.h"

// Shows pictures, a part of Folf-OS.

#define MAX_ZOOM 800 // percent
#define MIN_ZOOM 5

static struct Picture picture;
static const char* problem;
static size_t picture_end; // room that is used for it
static char folder[PATH_SIZE];
static char path[PATH_SIZE];
static int zoom; // percent, or 0 to fit in the window
static int middle_x; // the place in the picture that is in the middle of the window
static int middle_y;
static const char* message;

static int smallest(int a, int b) {
    return a < b ? a : b;
}

static int limit(int value, int min, int max) {
    return value > max ? max : value < min ? min : value;
}

// ---- Showing ----

static int get_width() {
    return window_columns * CELL_WIDTH;
}

static int get_height() {
    return (window_rows - 2) * CELL_HEIGHT;
}

// How big it is when all of it fits, in percent. Small pictures don't grow.
static int fitting_zoom() {
    int across = (int64_t) get_width() * 100 / picture.width;
    int down = (int64_t) get_height() * 100 / picture.height;

    return limit(smallest(across, down), 1, 100);
}

static uint32_t* draw_picture() {
    int width = get_width();
    int height = get_height();
    uint32_t* pixels = room_take((size_t) width * height * sizeof(uint32_t));
    int percent = zoom != 0 ? zoom : 100;
    int from_width = smallest(picture.width, (int64_t) width * 100 / percent);
    int from_height = smallest(picture.height, (int64_t) height * 100 / percent);

    if (pixels == NULL) {
        return NULL;
    }
    memset(pixels, 0, (size_t) width * height * sizeof(uint32_t));
    int to_width = limit((int64_t) from_width * percent / 100, 1, width);
    int to_height = limit((int64_t) from_height * percent / 100, 1, height);
    if (zoom == 0) {
        bool is_wider = (int64_t) picture.width * height > (int64_t) picture.height * width;
        from_width = picture.width;
        from_height = picture.height;
        to_width = smallest(from_width, is_wider ? width : (int64_t) from_width * height / from_height);
        to_height = smallest(from_height, is_wider ? (int64_t) from_height * width / from_width : height);
        to_width = to_width > 0 ? to_width : 1;
        to_height = to_height > 0 ? to_height : 1;
    }
    middle_x = limit(middle_x, from_width / 2, picture.width - from_width + from_width / 2);
    middle_y = limit(middle_y, from_height / 2, picture.height - from_height + from_height / 2);
    picture_scale(&picture, middle_x - from_width / 2, middle_y - from_height / 2, from_width, from_height,
        pixels + (int64_t) (height - to_height) / 2 * width + (width - to_width) / 2, width, to_width, to_height);
    return pixels;
}

static size_t add_number(char* text, size_t length, int number) {
    char digits[12];
    int count = 0;

    do {
        digits[count++] = '0' + number % 10;
        number /= 10;
    } while (number > 0);
    while (count > 0) {
        text[length++] = digits[--count];
    }
    return length;
}

// "cat.png  800 x 600  50%"
static void make_title(char title[PATH_SIZE + 64]) {
    const char* name = path_name(path);
    size_t length = strlen(name);

    memcpy(title, name, length);
    if (problem == NULL) {
        memcpy(title + length, "  ", 2);
        length = add_number(title, length + 2, picture.width);
        memcpy(title + length, " x ", 3);
        length = add_number(title, length + 3, picture.height);
        memcpy(title + length, "  ", 2);
        length = add_number(title, length + 2, zoom != 0 ? zoom : fitting_zoom());
        title[length++] = '%';
    }
    title[length] = '\0';
}

static void draw() {
    char title[PATH_SIZE + 64];
    const char* reason = problem;

    make_title(title);
    window_clear(title);
    room_reset(picture_end);
    if (reason == NULL) {
        uint32_t* pixels = draw_picture();

        if (pixels != NULL) {
            window_pixels(0, 1, window_columns, window_rows - 2, pixels);
        } else {
            reason = PICTURE_NO_MEMORY;
        }
    }
    if (reason != NULL) {
        window_text(1, 2, "Can't show this:", LIGHT_RED, BLACK);
        window_text(1, 3, reason, WHITE, BLACK);
    }

    int column = window_button(0, window_rows - 1, "<", 'p', false);
    column = window_button(column, window_rows - 1, ">", 'n', false);
    if (problem == NULL) {
        column = window_button(column, window_rows - 1, "-", '-', false);
        column = window_button(column, window_rows - 1, "+", '+', false);
        column = window_button(column, window_rows - 1, "Fit", 'f', zoom == 0);
        column = window_button(column, window_rows - 1, "Background", 'b', false);
    }
    column = window_button(column, window_rows - 1, "List", KEY_ESCAPE, false);
    if (message != NULL) {
        window_text(column, window_rows - 1, message, YELLOW, BLACK);
    }
    window_show();
}

// ---- Opening ----

static void open_picture() {
    uint8_t* data;
    size_t size;

    window_clear(path_name(path));
    window_text(1, 2, "Reading the picture...", WHITE, BLACK);
    window_show();
    room_reset(0);
    problem = room_read_file(path, &data, &size);
    if (problem == NULL) {
        problem = picture_read(data, size, &picture);
    }
    picture_end = problem == NULL ? room_used() : 0;
    zoom = 0;
    middle_x = picture.width / 2;
    middle_y = picture.height / 2;
    message = NULL;
}

// Go to the next picture in the folder, or the one before.
static void open_other(int step) {
    int place = -1;

    if (folder_read(folder) < 0 || num_folder_items == 0) {
        return;
    }
    for (int i = 0; i < num_folder_items; i++) {
        place = strcmp(folder_items[i].name, path_name(path)) == 0 ? i : place;
    }
    for (int i = 0; i < num_folder_items; i++) {
        place = (place + step + num_folder_items) % num_folder_items;
        if (!folder_items[place].is_folder) {
            break;
        }
    }
    if (!folder_items[place].is_folder) {
        memcpy(path, folder, PATH_SIZE);
        folder_go(path, folder_items[place].name);
        open_picture();
    }
}

static void use_as_background() {
    struct Background background;
    int width;
    int height;

    message = "Couldn't change the background.";
    if (!desktop_get_size(&width, &height)) {
        return;
    }
    background_load(&background);
    memcpy(background.picture, path, PATH_SIZE);
    room_reset(picture_end);
    const uint32_t* pixels = background_draw(&background, &picture, width, height);
    if (pixels != NULL && desktop_set_background(background.color, pixels, width, height)) {
        message = background_save(&background) ? "Done. See also Settings." : "Done, but not saved.";
    }
}

// ---- Keys ----

static void change_zoom(bool is_bigger) {
    static const int steps[] = { MIN_ZOOM, 10, 15, 25, 35, 50, 75, 100, 150, 200, 300, 400, 600, MAX_ZOOM };
    int count = sizeof(steps) / sizeof(steps[0]);
    int now = zoom != 0 ? zoom : fitting_zoom();

    for (int i = 0; i < count; i++) {
        int step = steps[is_bigger ? i : count - 1 - i];

        if (is_bigger ? step > now : step < now) {
            zoom = step;
            return;
        }
    }
}

static void move(int across, int down) {
    int percent = zoom != 0 ? zoom : fitting_zoom();

    // a quarter of the window
    middle_x += across * (int64_t) get_width() * 25 / percent;
    middle_y += down * (int64_t) get_height() * 25 / percent;
}

// Until Esc.
static void view() {
    open_picture();
    while (true) {
        draw();
        int key = window_read_key();

        if (key != KEY_CHANGED) {
            message = NULL;
        }
        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        // arrows move a picture that is too big, and otherwise change it
        bool is_big = problem == NULL && zoom != 0 && zoom > fitting_zoom();
        if (key == 'n' || key == ' ' || key == KEY_PAGE_DOWN || (key == KEY_RIGHT && !is_big)) {
            open_other(1);
        } else if (key == 'p' || key == '\b' || key == KEY_PAGE_UP || (key == KEY_LEFT && !is_big)) {
            open_other(-1);
        } else if (problem != NULL) {
            continue;
        } else if (key == '+' || key == '=') {
            change_zoom(true);
        } else if (key == '-') {
            change_zoom(false);
        } else if (key == 'f' || key == '0') {
            zoom = 0;
        } else if (key == '1') {
            zoom = 100;
        } else if (key == 'b') {
            use_as_background();
        } else if (key == KEY_LEFT || key == KEY_RIGHT) {
            move(key == KEY_LEFT ? -1 : 1, 0);
        } else if (key == KEY_UP || key == KEY_DOWN) {
            move(0, key == KEY_UP ? -1 : 1);
        }
    }
}

int main(int argc, char** argv) {
    struct FolderItem item = { .next = 0 };
    int width;
    int height;

    if (!desktop_get_size(&width, &height) || !window_start()) {
        print("Pictures only works on the desktop. To start it, type: desktop\n");
        return 1;
    }
    if (!full_path(argc > 1 ? argv[1] : NULL, path)) {
        print("There is no such place.\n");
        return 1;
    }
    bool is_file = folder_next(path, &item) < 0;
    while (true) {
        if (!is_file && !folder_choose("Pictures", path)) {
            return 0;
        }
        is_file = false;
        memcpy(folder, path, PATH_SIZE);
        folder_go(folder, "..");
        view();
    }
}
