// Tests for the login screen. Runs on the build machine: make test
// With the name of a folder, it also saves pictures of the screen there.
#include "../src/intf/font.h"
#include "../src/impl/kernel/gui.c"
#define start canvas_first
#define shape pointer_shape
#include "../src/impl/kernel/canvas.c"
#undef start
#undef PAGE_SIZE
#include "../src/impl/kernel/login_screen.c"
#include "../src/impl/kernel/date.c"

#include <stdio.h>
#include <stdlib.h>

char* strcpy(char* to, const char* from);

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- A pretend computer ----

#define ROW 2100
static uint32_t video[ROW * 1200];
static uint32_t wanted_width = 800, wanted_height = 600;
static bool graphics_work = true, mouse_works = true, is_text = true, caps_lock;
static struct Task task;
static uint64_t now;
static const char* folder;

// What happens, one step for each rest: a key, 'C' for a click on a button, 'W' to look
// at the screen and 'L' for Caps Lock
struct Step { char what; int key; };
static struct Step steps[200];
static int num_steps, next_step;
static bool has_key, has_change;
static struct MouseChange next_change;
static int logins;
static char last_name[20], last_password[PASSWORD_SIZE];

static struct Account people[MAX_ACCOUNTS];
static int num_people;

bool graphics_start(struct Graphics* g, uint32_t size) {
    (void) size;
    if (!graphics_work) return false;
    *g = (struct Graphics) { video, wanted_width, wanted_height, ROW };
    is_text = false;
    return true;
}
void graphics_end() { is_text = true; }
uint32_t screen_size_wanted() { return 0; }
void vga_read_font() { CHECK(is_text); }
const uint8_t (*vga_font())[VGA_CHARACTER_SIZE] { return built_in_font; }
void console_move_main(bool to_memory) { (void) to_memory; CHECK(is_text); }
__attribute__((noreturn)) void crash(const char* reason) { printf("crash: %s\n", reason); exit(1); }
bool mouse_start() { return mouse_works; }
void mouse_stop() {}
bool mouse_take_change(struct MouseChange* change) { *change = next_change; bool had = has_change; has_change = false; return had; }
void* pages_alloc(uint64_t count) { return calloc(count, 4096); }
void pages_free(void* p, uint64_t count) { (void) count; free(p); }
struct Task* tasks_current() { return &task; }
uint64_t clock_ms() { return 1798854900000 + now; }
uint64_t timer_ms() { return now; }
void net_poll() {}
char to_lower(char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }
bool keyboard_is_caps_lock_on() { return caps_lock; }
bool keyboard_has_typed() { return has_key; }
char keyboard_read_char() { CHECK(has_key); has_key = false; return steps[next_step - 1].key; }
void keyboard_forget_typed() { has_key = false; }
int accounts_count() { return num_people; }
const struct Account* accounts_get(int i) { CHECK(i >= 0 && i < num_people); return &people[i]; }
const struct Account* accounts_login(const char* name, const char* typed) {
    logins++;
    strcpy(last_name, name);
    strcpy(last_password, typed);
    for (int i = 0; i < num_people; i++) if (strcmp(people[i].name, name) == 0 && strcmp(typed, "right") == 0) return &people[i];
    return NULL;
}

static void save_picture(int number) {
    char path[300];
    snprintf(path, sizeof(path), "%s/login%d.ppm", folder, number);
    FILE* f = fopen(path, "wb");
    fprintf(f, "P6 %d %d 255\n", canvas_width(), canvas_height());
    for (int y = 0; y < canvas_height(); y++) for (int x = 0; x < canvas_width(); x++) {
        uint32_t p = video[y * ROW + x];
        fputc(p >> 16, f); fputc(p >> 8, f); fputc(p, f);
    }
    fclose(f);
}

static void move_to(int button, bool was_clicked, bool is_down) {
    CHECK(button < num_buttons);
    next_change = (struct MouseChange) { .x = buttons[button].area.x + 5 - mouse_x, .y = buttons[button].area.y + 5 - mouse_y, .was_clicked = was_clicked, .is_down = is_down };
    has_change = true;
}

void timer_rest() {
    now += 10;
    CHECK(now < 1000000);
    if (has_key || has_change || message != NULL || is_over) return;
    if (next_step == num_steps) return;
    struct Step* step = &steps[next_step++];
    switch (step->what) {
        case 'K': has_key = true; break;
        case 'C': move_to(step->key, true, false); break;
        case 'D': move_to(step->key, true, true); break; // only down
        case 'U': move_to(step->key, false, false); break; // only up
        case 'L': caps_lock = !caps_lock; break;
        case 'W': if (folder != NULL) save_picture(step->key); break;
    }
}

static void add(char what, int key) { steps[num_steps++] = (struct Step) { what, key }; }
static void add_text(const char* text) { while (*text != '\0') add('K', (uint8_t) *text++); }

static enum LoginEnd run(const struct Account** account) {
    next_step = 0;
    now = 0;
    enum LoginEnd result = login_screen_run("This is another version. Log in to keep it. If something is wrong, restart to go back.", account);
    CHECK(next_step == num_steps && !task.wants_all_keys && password[0] == '\0');
    for (size_t i = 0; i < sizeof(password); i++) CHECK(password[i] == '\0');
    num_steps = 0;
    return result;
}

static void set_people(int count) {
    num_people = count;
    memset(people, 0, sizeof(people));
    for (int i = 0; i < count; i++) snprintf(people[i].name, sizeof(people[i].name), "%c%s", 'a' + i, i % 2 ? "nna" : "bcdefgh");
}

static void check_layout() {
    for (int i = 0; i < num_buttons; i++) {
        struct Area a = buttons[i].area;
        CHECK(a.x >= 0 && a.y >= 0 && a.x + a.width <= canvas_width() && a.y + a.height <= canvas_height());
        for (int j = 0; j < i; j++) {
            struct Area b = buttons[j].area;
            CHECK(a.x + a.width <= b.x || b.x + b.width <= a.x || a.y + a.height <= b.y || b.y + b.height <= a.y);
        }
    }
}

static void test_one_account() {
    const struct Account* account;

    set_people(1);
    add('W', 1);
    add_text("rihg\b\bght"); // corrected
    add('W', 2);
    add('K', '\n');
    CHECK(run(&account) == LOGIN_DONE && account == &people[0] && strcmp(last_password, "right") == 0);

    logins = 0;
    add('K', 27); // nowhere to go back to
    add('K', '\t'); add('K', KEY_RIGHT); add('K', '\n');
    CHECK(run(&account) == LOGIN_TEXT && account == NULL && logins == 0);
    add('K', KEY_BACK_TAB); add('K', ' ');
    CHECK(run(&account) == LOGIN_SHUT_DOWN);
    add('C', 3);
    CHECK(run(&account) == LOGIN_RESTART);

    // released somewhere else
    add('D', 3); add('U', 4); add('C', 2);
    CHECK(run(&account) == LOGIN_TEXT);

    // longer than any password
    for (int i = 0; i < 100; i++) add('K', 'x');
    add('W', 3);
    add('K', 27); add_text("right"); add('C', 1);
    CHECK(run(&account) == LOGIN_DONE);

    // keys that type nothing
    add('K', 3); add('K', 200); add('K', KEY_HOME); add_text("right"); add('K', KEY_PAGE_UP); add('K', '\n');
    CHECK(run(&account) == LOGIN_DONE && strcmp(last_password, "right") == 0);
}

static void test_wrong_password() {
    const struct Account* account;

    set_people(2);
    open_page(1);
    strcpy(password, "wrong");
    is_over = false;
    now = 0;
    selected = 1;
    log_in(&account);
    CHECK(account == NULL && !is_over && now >= WRONG_PASSWORD_WAIT && password[0] == '\0' && selected == 0 && strcmp(last_name, people[1].name) == 0);
    draw();
    if (folder != NULL) save_picture(4);
    type('x');
    CHECK(message == NULL && strcmp(password, "x") == 0);
}

static void test_many_accounts(int first) {
    const struct Account* account;

    for (int count = first; count <= MAX_ACCOUNTS; count += count == 2 ? 4 : 5) { // 2, 6, 11 and 16
        set_people(count);
        open_page(-1);
        check_layout();
        open_page(count - 1);
        check_layout();

        // everyone can be reached with the arrows, the letter and the mouse
        for (int i = 0; i < count; i++) {
            for (int j = 0; j < i % count_columns(); j++) add('K', KEY_RIGHT);
            for (int j = 0; j < i / count_columns(); j++) add('K', KEY_DOWN);
            if (i == count - 1) add('W', 10 + count);
            add_text("\nright\n");
            CHECK(run(&account) == LOGIN_DONE && account == &people[i]);
            add('K', 'A' + i); add_text("\nright\n");
            CHECK(run(&account) == LOGIN_DONE && account == &people[i]);
            add('C', i); add_text("right"); add('C', 1);
            CHECK(run(&account) == LOGIN_DONE && account == &people[i]);
        }

        // back to the first page: with Escape or the button, and nothing typed is left
        add_text("\nrig\033b\nright\n");
        CHECK(run(&account) == LOGIN_DONE && account == &people[1]);
        add_text("\nrig"); add('C', 2); add('K', 'b'); add_text("\nright\n");
        CHECK(run(&account) == LOGIN_DONE && account == &people[1]);

        // below the accounts is the bar, and above it the accounts
        for (int i = 0; i < 5; i++) add('K', KEY_DOWN);
        add('K', KEY_UP); add_text("\nright\n");
        CHECK(run(&account) == LOGIN_DONE && account == &people[count - 1]);
    }
}

// Any keys and clicks: nothing may go wrong.
static void test_anything() {
    srand(1);
    set_people(7);
    for (int round = 0; round < 300; round++) {
        const struct Account* account;
        open_page(-1);
        is_over = false;
        for (int i = 0; i < 100 && !is_over; i++) {
            if (rand() % 4 == 0) {
                next_change = (struct MouseChange) { .x = rand() % 900 - 450, .y = rand() % 700 - 350, .was_clicked = rand() % 2, .is_down = rand() % 2 };
                has_change = true;
                handle_mouse(&account);
            } else {
                handle_key(rand(), &account);
            }
            CHECK(selected >= 0 && selected < num_buttons && pressed < num_buttons && strlen(password) < sizeof(password));
            if (i % 20 == 0) draw();
        }
    }
}

static void test_clock() {
    static const char* const days[] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };
    static const char* const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const int lengths[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    char text[CLOCK_TEXT_SIZE], right[60];
    uint64_t day = 0;

    // every day until 2100, which has no 29 February
    for (int year = 1970; year <= 2100; year++) for (int month = 0; month < 12; month++) {
        int length = lengths[month] + (month == 1 && year % 4 == 0 && year != 2100);
        for (int i = 1; i <= length; i++, day++) {
            int minute = day * 7 % 1440;
            clock_to_text((day * 1440 + minute) * 60000 + 59999, text);
            snprintf(right, sizeof(right), "%s %d %s %d  %02d:%02d", days[day % 7], i, months[month], year, minute / 60, minute % 60);
            CHECK(strcmp(text, right) == 0);
        }
    }
    CHECK(strlen(text) * FONT_WIDTH + 8 <= CLOCK_WIDTH);
    now = 0;
    gui_update_clock();
    CHECK(strcmp(clock_text, "Sat 2 Jan 2027  01:55") == 0 && !gui_update_clock());
    now = 60000;
    CHECK(gui_update_clock() && !gui_update_clock());
}

int main(int argc, char** argv) {
    folder = argc > 1 ? argv[1] : NULL;
    graphics_work = false;
    CHECK(gui_open() != NULL && !gui_is_open() && is_text);
    graphics_work = true;
    CHECK(gui_open() == NULL && gui_open() == NULL && gui_is_open() && gui_has_mouse() && !is_text);

    test_clock();
    test_one_account();
    test_wrong_password();
    test_many_accounts(2);
    test_anything();

    // bigger, and without a mouse
    gui_close();
    CHECK(!gui_is_open() && is_text);
    mouse_works = false;
    wanted_width = 1920; wanted_height = 1080;
    CHECK(gui_open() == NULL && !gui_has_mouse());
    test_many_accounts(MAX_ACCOUNTS);
    gui_close();
    printf("login: all tests passed\n");
    return 0;
}
