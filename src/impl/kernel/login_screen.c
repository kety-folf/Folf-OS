#include "login_screen.h"
#include "background.h"
#include "canvas.h"
#include "gui.h"
#include "keyboard.h"
#include "net.h"
#include "sha256.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "vga.h"

#include <stddef.h>

// There are two pages: choose an account, and type its password. Everything that can
// be chosen is a button, also an account and the place for the password. One of them is
// selected: Enter presses that one, and Tab and the arrows go to another.

#define BAR_HEIGHT 28
#define BAR_MARGIN 3
#define BAR_BUTTON_WIDTH 112

#define BIG 3 // times as big as normal letters
#define TITLE_TOP 16 // these are from the top of the page
#define ACCOUNTS_TOP 136
#define PAGE_HEIGHT 520

#define TILE_WIDTH 120
#define TILE_HEIGHT 112
#define MOST_COLUMNS 6
#define PICTURE_SIZE 64
#define PICTURE_TOP 10

#define FIELD_WIDTH 280
#define FIELD_HEIGHT 28
#define FIELD_TOP (ACCOUNTS_TOP + TILE_HEIGHT + 28)
#define BUTTONS_TOP (FIELD_TOP + FIELD_HEIGHT + 12)
#define MESSAGE_TOP (BUTTONS_TOP + FIELD_HEIGHT + 20)

#define COLOR_TEXT 0xFFFFFF
#define COLOR_LESS 0xB8D4D8 // on the background
#define COLOR_PROBLEM 0xFFD060
#define COLOR_FIELD 0xFFFFFF

enum Kind {
    BUTTON_ACCOUNT,
    BUTTON_PASSWORD, // where it is typed
    BUTTON_LOG_IN,
    BUTTON_BACK,
    BUTTON_RESTART,
    BUTTON_SHUT_DOWN,
    BUTTON_TEXT,
};

struct Button {
    enum Kind kind;
    struct Area area;
    const char* text;
    int account;
};

static struct Button buttons[MAX_ACCOUNTS + 3];
static int num_buttons;
static int selected;
static int pressed; // held down with the mouse, or -1

static int chosen; // whose password is being typed, or -1 on the first page
static char password[PASSWORD_SIZE];
static const char* message;
static const char* notice;

static bool is_over;
static enum LoginEnd end;

// ---- Where things are ----

static int page_top() {
    int space = canvas_height() - BAR_HEIGHT - PAGE_HEIGHT;

    return space > 0 ? space / 2 : 0;
}

static struct Area centered(int top, int width, int height) {
    return (struct Area) { (canvas_width() - width) / 2, page_top() + top, width, height };
}

static void add_button(enum Kind kind, struct Area area, const char* text, int account) {
    buttons[num_buttons++] = (struct Button) { kind, area, text, account };
}

static int count_columns() {
    return accounts_count() < MOST_COLUMNS ? accounts_count() : MOST_COLUMNS;
}

static void add_accounts() {
    int columns = count_columns();

    for (int i = 0; i < accounts_count(); i++) {
        int in_row = accounts_count() - i / columns * columns;
        in_row = in_row < columns ? in_row : columns; // the last row can have fewer
        struct Area area = centered(ACCOUNTS_TOP + i / columns * TILE_HEIGHT, in_row * TILE_WIDTH, TILE_HEIGHT);

        area.x += i % columns * TILE_WIDTH;
        area.width = TILE_WIDTH;
        add_button(BUTTON_ACCOUNT, area, accounts_get(i)->name, i);
    }
}

static void add_password() {
    struct Area row = centered(BUTTONS_TOP, FIELD_WIDTH, FIELD_HEIGHT);
    bool has_others = accounts_count() > 1;
    int width = has_others ? (FIELD_WIDTH - 8) / 2 : FIELD_WIDTH;

    add_button(BUTTON_PASSWORD, centered(FIELD_TOP, FIELD_WIDTH, FIELD_HEIGHT), "", 0);
    add_button(BUTTON_LOG_IN, (struct Area) { row.x, row.y, width, row.height }, "Log in", 0);
    if (has_others) {
        add_button(BUTTON_BACK, (struct Area) { row.x + FIELD_WIDTH - width, row.y, width, row.height }, "Someone else", 0);
    }
}

static void add_bar() {
    static const struct { enum Kind kind; const char* text; } bar[] = {
        { BUTTON_TEXT, "Text screen" }, { BUTTON_RESTART, "Restart" }, { BUTTON_SHUT_DOWN, "Shut down" },
    };

    for (int i = 0; i < 3; i++) {
        struct Area area = { BAR_MARGIN + i * (BAR_BUTTON_WIDTH + BAR_MARGIN), canvas_height() - BAR_HEIGHT + BAR_MARGIN,
            BAR_BUTTON_WIDTH, BAR_HEIGHT - 2 * BAR_MARGIN };
        add_button(bar[i].kind, area, bar[i].text, 0);
    }
}

// Go to the page for the password of an account, or to the first one for -1.
static void open_page(int account) {
    memset(password, 0, sizeof(password));
    message = NULL;
    chosen = account;
    num_buttons = 0;
    selected = 0;
    pressed = -1;
    if (account < 0) {
        add_accounts();
    } else {
        add_password();
    }
    add_bar();
}

// ---- Drawing ----

static void draw_big(int x, int y, const char* text, uint32_t color, uint32_t background) {
    for (; *text != '\0'; text++) {
        canvas_big_char(x, y, BIG * FONT_WIDTH, BIG * FONT_HEIGHT, vga_font()[(uint8_t) *text], color, background);
        x += BIG * FONT_WIDTH;
    }
}

static void draw_centered(struct Area area, const char* text, uint32_t color, uint32_t background) {
    int length = strlen(text) * FONT_WIDTH;

    gui_draw_label(area, length < area.width ? (area.width - length) / 2 : 0, text, color, background);
}

// Everyone has a color with their first letter on it.
static void draw_account(int number, struct Area tile, uint32_t background) {
    static const uint32_t colors[] = { 0x35608F, 0xA06A1C, 0x3E7A3A, 0x7A4A8C, 0x9C3550, 0x2F8F8F, 0x4A4F8F, 0x5F5F5F };
    const struct Account* account = accounts_get(number);
    char letter[2] = { account->name[0] >= 'a' && account->name[0] <= 'z' ? account->name[0] - 'a' + 'A' : account->name[0], '\0' };
    struct Area picture = { tile.x + (tile.width - PICTURE_SIZE) / 2, tile.y + PICTURE_TOP, PICTURE_SIZE, PICTURE_SIZE };
    uint32_t color = colors[number % (sizeof(colors) / sizeof(colors[0]))];

    canvas_fill(picture.x - 2, picture.y - 2, PICTURE_SIZE + 4, PICTURE_SIZE + 4, COLOR_TEXT);
    canvas_fill(picture.x, picture.y, PICTURE_SIZE, PICTURE_SIZE, color);
    draw_big(picture.x + (PICTURE_SIZE - BIG * FONT_WIDTH) / 2, picture.y + (PICTURE_SIZE - BIG * FONT_HEIGHT) / 2, letter, COLOR_TEXT, color);
    draw_centered((struct Area) { tile.x, picture.y + PICTURE_SIZE + 6, tile.width, FONT_HEIGHT + 8 }, account->name, COLOR_TEXT, background);
}

static void draw_password(const struct Button* button, bool is_selected) {
    struct Area area = button->area;
    int room = (area.width - 16) / FONT_WIDTH - 1;
    int length = strlen(password);
    int shown = length < room ? length : room;

    gui_draw_box(area, true);
    canvas_fill(area.x + 2, area.y + 2, area.width - 4, area.height - 4, COLOR_FIELD);
    if (length == 0) {
        gui_draw_label(area, 8 + 2 * FONT_WIDTH, "Password", COLOR_OTHER_TITLE, COLOR_FIELD);
    }
    for (int i = 0; i < shown; i++) {
        canvas_fill(area.x + 9 + i * FONT_WIDTH, area.y + area.height / 2 - 3, 6, 6, COLOR_EDGE);
    }
    if (is_selected) {
        canvas_fill(area.x + 8 + shown * FONT_WIDTH, area.y + 6, 2, area.height - 12, COLOR_EDGE);
    }
}

static void draw_button(int number) {
    const struct Button* button = &buttons[number];
    struct Area area = button->area;
    bool is_selected = number == selected;

    if (button->kind == BUTTON_ACCOUNT) {
        uint32_t background = is_selected ? COLOR_TITLE : BACKGROUND_NORMAL_COLOR;

        canvas_fill(area.x, area.y, area.width, area.height, background);
        draw_account(button->account, area, background);
        return;
    }
    if (button->kind == BUTTON_PASSWORD) {
        draw_password(button, is_selected);
        return;
    }
    gui_draw_box(area, number == pressed);
    draw_centered(area, button->text, COLOR_EDGE, COLOR_FACE);
    if (is_selected) {
        int width = strlen(button->text) * FONT_WIDTH;
        canvas_fill(area.x + (area.width - width) / 2, area.y + area.height - 5, width, 2, COLOR_TITLE);
    }
}

static void draw() {
    struct Area title = centered(TITLE_TOP, 7 * BIG * FONT_WIDTH, BIG * FONT_HEIGHT);
    struct Area under = centered(TITLE_TOP + BIG * FONT_HEIGHT + 20, canvas_width(), 24);
    struct Area bar = { 0, canvas_height() - BAR_HEIGHT, canvas_width(), BAR_HEIGHT };

    canvas_set_clip(0, 0, canvas_width(), canvas_height());
    canvas_fill(0, 0, canvas_width(), canvas_height(), BACKGROUND_NORMAL_COLOR);
    draw_big(title.x, title.y, "Folf-OS", COLOR_TEXT, BACKGROUND_NORMAL_COLOR);
    gui_draw_box(bar, false);
    gui_draw_clock(bar);
    gui_draw_version();

    if (chosen < 0) {
        draw_centered(under, "Who is using this computer?", COLOR_TEXT, BACKGROUND_NORMAL_COLOR);
    } else {
        draw_account(chosen, centered(ACCOUNTS_TOP, TILE_WIDTH, TILE_HEIGHT), BACKGROUND_NORMAL_COLOR);
        if (message != NULL) {
            draw_centered(centered(MESSAGE_TOP, canvas_width(), 24), message, COLOR_PROBLEM, BACKGROUND_NORMAL_COLOR);
        } else if (keyboard_is_caps_lock_on()) {
            draw_centered(centered(MESSAGE_TOP, canvas_width(), 24), "Caps Lock is on.", COLOR_PROBLEM, BACKGROUND_NORMAL_COLOR);
        }
    }
    for (int i = 0; i < num_buttons; i++) {
        draw_button(i);
    }
    if (notice != NULL) {
        draw_centered((struct Area) { 0, bar.y - 28, bar.width, 24 }, notice, COLOR_LESS, BACKGROUND_NORMAL_COLOR);
    }
    canvas_show(0, 0, canvas_width(), canvas_height());
}

// ---- Logging in ----

// The mouse pointer keeps moving, but nothing else can be done.
static void wait(uint64_t time) {
    struct MouseChange change;
    uint64_t start = timer_ms();

    while (timer_ms() - start < time) {
        net_poll();
        if (gui_take_mouse(&change)) {
            canvas_move_pointer(mouse_x, mouse_y, POINTER_ARROW);
        }
        timer_rest();
    }
    keyboard_forget_typed();
}

static void log_in(const struct Account** account) {
    message = "One moment...";
    draw();
    *account = accounts_login(accounts_get(chosen)->name, password);
    memset(password, 0, sizeof(password));
    if (*account != NULL) {
        is_over = true;
        end = LOGIN_DONE;
        return;
    }
    wait(WRONG_PASSWORD_WAIT);
    message = "That password is wrong. Try again.";
    selected = 0;
}

static void finish(enum LoginEnd how) {
    is_over = true;
    end = how;
}

static void press(int number, const struct Account** account) {
    selected = number;
    switch (buttons[number].kind) {
        case BUTTON_ACCOUNT: open_page(buttons[number].account); break;
        case BUTTON_PASSWORD: break;
        case BUTTON_LOG_IN: log_in(account); break;
        case BUTTON_BACK: open_page(-1); break;
        case BUTTON_RESTART: finish(LOGIN_RESTART); break;
        case BUTTON_SHUT_DOWN: finish(LOGIN_SHUT_DOWN); break;
        case BUTTON_TEXT: finish(LOGIN_TEXT); break;
    }
}

// ---- The keyboard ----

// Up and down go to the next row of accounts, and below those is the bar.
static void move_row(int direction) {
    int count = chosen < 0 ? accounts_count() : 0;
    int next = selected + direction * count_columns();

    if (count == 0) {
        selected = (selected + direction + num_buttons) % num_buttons;
    } else if (selected >= count) {
        selected = direction < 0 ? count - 1 : selected;
    } else if (next >= 0) {
        selected = next < count ? next : count;
    }
}

static void type(char key) {
    size_t length = strlen(password);

    if (chosen < 0) {
        // the next account that starts with this letter
        for (int i = 1; i <= accounts_count(); i++) {
            int number = (selected + i) % accounts_count();

            if (accounts_get(number)->name[0] == to_lower(key)) {
                selected = number;
                return;
            }
        }
        return;
    }
    selected = 0;
    message = NULL;
    if (length + 1 < sizeof(password)) {
        password[length] = key;
        password[length + 1] = '\0';
    }
}

static void handle_key(uint8_t key, const struct Account** account) {
    size_t length = strlen(password);

    if (key == '\n') {
        // in the password, it means that this is all of it
        press(chosen >= 0 && selected == 0 ? 1 : selected, account);
    } else if (key == '\t' || key == KEY_RIGHT) {
        selected = (selected + 1) % num_buttons;
    } else if (key == KEY_BACK_TAB || key == KEY_LEFT) {
        selected = (selected + num_buttons - 1) % num_buttons;
    } else if (key == KEY_UP || key == KEY_DOWN) {
        move_row(key == KEY_UP ? -1 : 1);
    } else if (key == 27 && chosen >= 0) {
        open_page(accounts_count() > 1 ? -1 : chosen);
    } else if (key == '\b' && length > 0) {
        password[length - 1] = '\0';
        selected = 0;
    } else if (key == ' ' && !(chosen >= 0 && selected == 0)) {
        press(selected, account);
    } else if (key >= ' ' && key < 127) {
        type(key);
    }
}

// ---- The mouse ----

static int find_button(int x, int y) {
    for (int i = 0; i < num_buttons; i++) {
        if (is_inside(&buttons[i].area, x, y)) {
            return i;
        }
    }
    return -1;
}

// True if something must be drawn again.
static bool handle_mouse(const struct Account** account) {
    struct MouseChange change;
    bool is_changed = false;

    if (!gui_take_mouse(&change)) {
        return false;
    }
    if (change.was_clicked) {
        pressed = find_button(mouse_x, mouse_y);
        selected = pressed >= 0 ? pressed : selected;
        is_changed = true;
    }
    if (!change.is_down && pressed >= 0) {
        int button = pressed;

        // it only counts if it is also released there
        pressed = -1;
        is_changed = true;
        if (button == find_button(mouse_x, mouse_y)) {
            press(button, account);
        }
    }
    canvas_move_pointer(mouse_x, mouse_y, POINTER_ARROW);
    return is_changed;
}

// ---- The screen ----

enum LoginEnd login_screen_run(const char* shown_notice, const struct Account** account) {
    struct Task* task = tasks_current();
    bool wanted_all_keys = task->wants_all_keys;
    bool was_caps_lock = keyboard_is_caps_lock_on();
    bool is_changed = true;

    *account = NULL;
    notice = shown_notice;
    is_over = false;
    task->wants_all_keys = true; // also the arrows
    keyboard_forget_typed();
    open_page(accounts_count() > 1 ? -1 : 0);
    if (gui_has_mouse()) {
        canvas_move_pointer(mouse_x, mouse_y, POINTER_ARROW);
    }

    while (!is_over) {
        if (was_caps_lock != keyboard_is_caps_lock_on()) {
            was_caps_lock = !was_caps_lock;
            is_changed = true;
        }
        is_changed |= gui_update_clock();
        if (is_changed) {
            draw();
        }
        is_changed = false;
        net_poll();
        while (!is_over && keyboard_has_typed()) {
            handle_key(keyboard_read_char(), account);
            is_changed = true;
        }
        if (!is_over) {
            is_changed |= handle_mouse(account);
        }
        timer_rest();
    }

    memset(password, 0, sizeof(password));
    task->wants_all_keys = wanted_all_keys;
    keyboard_forget_typed();
    return end;
}
