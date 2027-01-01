#include "app.h"
#include "browser/address.h"
#include "browser/page.h"
#include "browser/screen.h"

// A web browser for text. It shows what pages say and follows links. It can't
// fill in forms, run scripts or show pictures.

#define HISTORY_SIZE 30
#define MAX_ROOM (2 * 1024 * 1024)
#define MIN_ROOM (128 * 1024)
#define MESSAGE_SIZE 200
#define MIN_COLUMNS 24
#define MIN_ROWS 5
#define HELP "about:help"

static const char help_page[] =
    "<title>Folf-OS browser</title><h1>Folf-OS browser</h1>"
    "<p>This browser shows the text of web pages. Press <b>g</b> and type an address, like example.com."
    "<h2>Keys</h2><pre>"
    "Up, Down          Scroll\n"
    "Page Up, Page Down, Space\n"
    "Home, End         Top and bottom\n"
    "Tab, Right        Next link\n"
    "Left              Link before it\n"
    "Enter             Follow the link\n"
    "Backspace         Back\n"
    "g                 Go to an address\n"
    "r                 Load again\n"
    "?                 This page\n"
    "Esc               Stop loading\n"
    "q                 Quit</pre>"
    "<h2>Is it safe?</h2>"
    "<p>With HTTPS, nobody can read along on the way. But this browser <b>can't check that a site is really the one it "
    "says it is</b>. Don't trust it with anything important."
    "<h2>Some pages to try</h2><ul>"
    "<li><a href='https://example.com/'>example.com</a>"
    "<li><a href='https://en.wikipedia.org/wiki/Arctic_fox'>Wikipedia: Arctic fox</a>"
    "<li><a href='https://text.npr.org/'>NPR, news as text</a>"
    "<li><a href='https://kety-folf.github.io/folf-packages/'>Packages for Folf-OS</a></ul>";

struct Visit {
    char address[ADDRESS_SIZE];
    int64_t top;
    int64_t link;
};

static struct Visit history[HISTORY_SIZE]; // the last one is the page that is open
static int num_visits;

static char* text; // of the page that is open
static char* new_text; // of the next one, so that we can stay here if it fails
static uint32_t room; // in each of them
static struct Page page;
static bool is_plain;
static bool is_cut;
static struct WebAnswer answer;

static int64_t top; // the first line that is visible
static int64_t chosen = -1; // a link, or -1
static char message[MESSAGE_SIZE]; // for the row at the bottom, until the next key
static bool is_bad_message;

// ---- Small things ----

static void copy_text(char* to, size_t size, const char* from) {
    size_t length = 0;

    for (; from[length] != '\0' && length + 1 < size; length++) {
        to[length] = from[length];
    }
    to[length] = '\0';
}

static void say(const char* first, const char* second, bool is_bad) {
    copy_text(message, sizeof(message), first);
    copy_text(message + strlen(message), sizeof(message) - strlen(message), second);
    is_bad_message = is_bad;
}

static struct Visit* current() {
    return &history[num_visits - 1];
}

// Without the place in the page, are these the same?
static bool is_same_page(const char* a, const char* b) {
    while (*a == *b && *a != '\0' && *a != '#') {
        a++;
        b++;
    }
    return (*a == '\0' || *a == '#') && (*b == '\0' || *b == '#');
}

static int64_t limit(int64_t value, int64_t highest) {
    return value > highest ? (highest > 0 ? highest : 0) : value < 0 ? 0 : value;
}

static int64_t last_top() {
    return (int64_t) page.num_lines - page_rows();
}

// ---- Showing ----

static void draw_line(int row, const struct Line* line) {
    for (int i = 0; i < line->length; i++) {
        const struct Cell* cell = &page.cells[line->start + i];
        bool is_chosen = cell->link != 0 && cell->link - 1 == chosen;

        put_char(line->indent + i + 1, row, cell->character, is_chosen ? BLACK : cell->color, is_chosen ? CYAN : BLACK);
    }
}

static void draw_top() {
    const char* address = current()->address;
    const char* kind = starts_with(address, "https:") ? " encrypted, site not checked "
        : starts_with(address, "http:") ? " not encrypted " : "";
    int kind_start = columns - (int) strlen(kind);

    if (kind_start < columns / 3) {
        kind = "";
        kind_start = columns;
    }
    fill_row(0, WHITE, BLUE);
    put_text(1, kind_start, 0, page.title[0] != '\0' ? page.title : address, WHITE, BLUE);
    put_text(kind_start, columns, 0, kind, kind[1] == 'n' ? YELLOW : LIGHT_GRAY, BLUE);
    fill_row(1, LIGHT_GRAY, BLUE);
    put_text(1, columns - 1, 1, address, LIGHT_GRAY, BLUE);
}

// How far down we are, in percent
static void draw_percent(int row) {
    int64_t percent = last_top() <= 0 ? 100 : top * 100 / last_top();
    char number[6] = "  0% ";

    number[2] = '0' + percent % 10;
    if (percent >= 10) {
        number[1] = '0' + percent / 10 % 10;
    }
    if (percent >= 100) {
        number[0] = '1';
    }
    put_text(columns - 5, columns, row, number, BLACK, LIGHT_GRAY);
}

static bool get_link_address(int64_t link, char address[ADDRESS_SIZE]) {
    static char base[ADDRESS_SIZE];

    // a page can say that its links start somewhere else
    if (page.base_length == 0 || !join_address(current()->address, page.text + page.base_start, page.base_length, base)) {
        copy_text(base, sizeof(base), current()->address);
    }
    const char* start = page.text + page.links[link].start;
    if (page.links[link].length > 0 && start[0] == '#') {
        copy_text(base, sizeof(base), current()->address);
    }
    return join_address(base, start, page.links[link].length, address);
}

static void draw_bottom() {
    static char address[ADDRESS_SIZE];
    int row = rows - 1;

    fill_row(row, BLACK, LIGHT_GRAY);
    if (message[0] != '\0') {
        fill_row(row, WHITE, is_bad_message ? RED : BLUE);
        put_text(1, columns, row, message, WHITE, is_bad_message ? RED : BLUE);
        return;
    }
    if (chosen >= 0) {
        put_text(1, columns - 6, row, get_link_address(chosen, address) ? address : "(not a web page)", BLACK, LIGHT_GRAY);
    } else {
        put_text(1, columns - 6, row, "g address  Tab links  Enter follow  Backspace back  ? help  q quit", BLACK, LIGHT_GRAY);
    }
    draw_percent(row);
}

static void draw() {
    for (int i = 0; i < page_rows(); i++) {
        fill_row(TOP_ROWS + i, LIGHT_GRAY, BLACK);
        if (top + i < page.num_lines) {
            draw_line(TOP_ROWS + i, &page.lines[top + i]);
        }
    }
    draw_top();
    draw_bottom();
    show_screen(-1, -1);
}

// ---- Pages ----

// Places can have letters like %20 in the address, but not in the page.
static const char* read_place(const char* address) {
    static char place[200];
    const char* from = find_place(address);
    size_t length = 0;

    if (from == NULL) {
        return NULL;
    }
    while (*from != '\0' && length + 1 < sizeof(place)) {
        int value = 0;
        int digits = 0;

        while (*from == '%' && digits < 2) {
            char digit = from[1 + digits];
            int number = digit >= '0' && digit <= '9' ? digit - '0' : digit >= 'A' && digit <= 'F' ? digit - 'A' + 10
                : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : -1;
            if (number < 0) {
                break;
            }
            value = value * 16 + number;
            digits++;
        }
        place[length++] = digits == 2 ? value : *from;
        from += digits == 2 ? 3 : 1;
    }
    place[length] = '\0';
    return place;
}

static void lay_out() {
    // one column stays empty on both sides
    page_lay_out(&page, columns - 2, read_place(current()->address), is_plain);
}

static void go_to_place() {
    top = limit(page.place_line, last_top());
    chosen = -1;
}

// The window has another size: keep about the same part of the page visible.
static void change_size() {
    uint32_t first = top < page.num_lines ? page.lines[top].start : 0;

    start_screen();
    lay_out();
    top = 0;
    while (top + 1 < page.num_lines && page.lines[top + 1].start <= first) {
        top++;
    }
    top = limit(top, last_top());
}

static bool contains(const char* data, size_t size, const char* wanted) {
    for (size_t i = 0; i < size; i++) {
        size_t letter = 0;

        while (i + letter < size && wanted[letter] != '\0' && (data[i + letter] | 32) == (wanted[letter] | 32)) {
            letter++;
        }
        if (wanted[letter] == '\0') {
            return true;
        }
    }
    return false;
}

// Is this something that we can show? Also finds out if it is plain text.
static bool check_type(bool* is_new_plain) {
    const char* type = answer.type;
    size_t start = answer.size < 1000 ? answer.size : 1000;

    *is_new_plain = false;
    if (starts_with(type, "text/html") || starts_with(type, "application/xhtml")) {
        return true;
    }
    if (type[0] == '\0') {
        *is_new_plain = !contains(new_text, start, "<html") && !contains(new_text, start, "<!doctype");
        return memcmp(new_text, "\x89PNG", 4) != 0;
    }
    *is_new_plain = true;
    return starts_with(type, "text/") || contains(type, strlen(type), "json") || contains(type, strlen(type), "xml")
        || contains(type, strlen(type), "javascript");
}

// Get a page and show it. If that fails, the old one stays.
static bool load(const char* address) {
    static char whole[ADDRESS_SIZE];
    bool is_new_plain = false;

    if (strcmp(address, HELP) == 0) {
        memcpy(new_text, help_page, sizeof(help_page));
        memset(&answer, 0, sizeof(answer));
        answer.size = sizeof(help_page) - 1;
        copy_text(answer.address, sizeof(answer.address), address);
    } else {
        say("Loading. Esc stops: ", address, false);
        draw();
        if (!web_get(address, new_text, room, &answer)) {
            say("That didn't work: ", answer.problem[0] != '\0' ? answer.problem : "not possible here", true);
            return false;
        }
        message[0] = '\0';
        if (!check_type(&is_new_plain)) {
            say("Not text. To save it, quit and use \"get\" with the address. It is: ", answer.type, true);
            return false;
        }
    }

    // the server never hears about the place in the page
    const char* place = find_place(address);
    copy_text(whole, sizeof(whole), answer.address[0] != '\0' ? answer.address : address);
    if (place != NULL && find_place(whole) == NULL && strlen(whole) + strlen(place) + 2 < sizeof(whole)) {
        size_t length = strlen(whole);
        whole[length] = '#';
        copy_text(whole + length + 1, sizeof(whole) - length - 1, place);
    }
    copy_text(current()->address, sizeof(current()->address), whole);

    char* old = text;
    text = new_text;
    new_text = old;
    page.text = text;
    page.size = answer.size;
    is_plain = is_new_plain;
    is_cut = answer.is_cut;
    start_screen(); // may have changed while loading
    lay_out();
    go_to_place();
    if (is_cut || page.is_full) {
        say("This page is too big. Only the first part is here.", "", false);
    }
    return true;
}

static void visit(const char* address) {
    static struct Visit old;

    // without room, forget the oldest
    if (num_visits == HISTORY_SIZE) {
        memmove(&history[0], &history[1], sizeof(history) - sizeof(history[0]));
        num_visits--;
    }
    if (num_visits > 0) {
        current()->top = top;
        current()->link = chosen;
        old = *current();
    }

    // show the old address while loading, because its page is still visible
    num_visits++;
    if (num_visits > 1) {
        *current() = old;
        if (is_same_page(old.address, address) && find_place(address) != NULL) {
            copy_text(current()->address, sizeof(current()->address), address);
            lay_out();
            go_to_place();
            return;
        }
    }
    if (!load(address)) {
        num_visits--;
    }
}

static void go_back() {
    if (num_visits < 2) {
        say("This is the first page.", "", false);
        return;
    }

    static struct Visit here;
    int64_t old_top = top;
    int64_t old_link = chosen;

    here = *current();
    num_visits--;
    bool is_same = is_same_page(here.address, current()->address);
    if (is_same) {
        lay_out();
    } else {
        // while it loads, the page here is still visible
        static struct Visit target;
        target = *current();
        *current() = here;
        if (!load(target.address)) {
            *current() = target;
            num_visits++;
            top = old_top;
            chosen = old_link;
            return;
        }
        current()->top = target.top;
        current()->link = target.link;
    }
    top = limit(current()->top, last_top());
    chosen = current()->link < page.num_links ? current()->link : -1;
}

// ---- Links ----

static bool is_visible(int64_t link) {
    return page.links[link].first_line != UINT32_MAX && page.links[link].last_line >= top
        && page.links[link].first_line < top + page_rows();
}

static void choose_link(int step) {
    int64_t link = chosen + step;

    // start with what is on the screen
    if (chosen < 0 || !is_visible(chosen)) {
        link = step > 0 ? 0 : (int64_t) page.num_links - 1;
        while (link >= 0 && link < page.num_links && (page.links[link].first_line == UINT32_MAX
            || (step > 0 ? page.links[link].last_line < top : page.links[link].first_line >= top + page_rows()))) {
            link += step;
        }
    }
    while (link >= 0 && link < page.num_links && page.links[link].first_line == UINT32_MAX) {
        link += step; // has no text
    }
    if (link < 0 || link >= page.num_links) {
        say(page.num_links == 0 ? "There are no links on this page." : step > 0 ? "That was the last link." : "That was the first link.", "", false);
        return;
    }

    chosen = link;
    if (!is_visible(link)) {
        top = limit((int64_t) page.links[link].first_line - page_rows() / 2, last_top());
    }
}

static void follow_link() {
    static char address[ADDRESS_SIZE];

    if (chosen < 0) {
        say("Choose a link with Tab first.", "", false);
    } else if (!get_link_address(chosen, address)) {
        say("This link isn't a web page.", "", false);
    } else {
        visit(address);
    }
}

// ---- Typing an address ----

static void ask_address() {
    static char typed[ADDRESS_SIZE];
    static char address[ADDRESS_SIZE];
    size_t length = 0;

    typed[0] = '\0';
    while (1) {
        int row = rows - 1;
        int room_left = columns - 9;
        const char* visible = typed + ((int) length > room_left ? length - room_left : 0);

        message[0] = '\0';
        draw();
        fill_row(row, WHITE, BLUE);
        int column = put_text(1, columns, row, "Go to: ", WHITE, BLUE);
        column = put_text(column, columns, row, visible, WHITE, BLUE);
        show_screen(column < columns ? column : columns - 1, row);

        int key = read_any_key();
        if (key == KEY_ESCAPE || key == 3) {
            return;
        } else if (key == KEY_CHANGED) {
            change_size();
        } else if (key == '\b') {
            if (length > 0) {
                typed[--length] = '\0';
            }
        } else if (key == '\n') {
            break;
        } else if (key >= ' ' && key < 0x7F && length + 1 < sizeof(typed)) {
            typed[length++] = key;
            typed[length] = '\0';
        }
    }

    if (complete_address(typed, address)) {
        visit(address);
    } else if (length > 0) {
        say("That address is too long.", "", true);
    }
}

// ---- Start ----

static bool get_memory() {
    // about 5 bytes for each byte of the page, and less if there isn't enough
    for (room = MAX_ROOM; room >= MIN_ROOM; room /= 2) {
        uint32_t text_size = room * 2;
        uint32_t cells_size = room / 2 * sizeof(struct Cell);
        uint32_t lines_size = room / 32 * sizeof(struct Line);
        uint32_t links_size = room / 64 * sizeof(struct Link);
        char* memory = memory_grow(text_size + cells_size + lines_size + links_size);

        if (memory != NULL) {
            text = memory;
            new_text = memory + room;
            page.cells = (struct Cell*) (memory + text_size);
            page.max_cells = room / 2;
            page.lines = (struct Line*) (memory + text_size + cells_size);
            page.max_lines = room / 32;
            page.links = (struct Link*) (memory + text_size + cells_size + lines_size);
            page.max_links = room / 64;
            return true;
        }
    }
    return false;
}

static bool handle_key(int key) {
    switch (key) {
        case KEY_CHANGED: change_size(); break;
        case KEY_DOWN: top = limit(top + 1, last_top()); break;
        case KEY_UP: top = limit(top - 1, last_top()); break;
        case ' ':
        case KEY_PAGE_DOWN: top = limit(top + page_rows() - 1, last_top()); break;
        case KEY_PAGE_UP: top = limit(top - page_rows() + 1, last_top()); break;
        case KEY_HOME: top = 0; break;
        case KEY_END: top = limit(last_top(), last_top()); break;
        case '\t':
        case KEY_RIGHT: choose_link(1); break;
        case KEY_BACK_TAB:
        case KEY_LEFT: choose_link(-1); break;
        case '\n': follow_link(); break;
        case '\b': go_back(); break;
        case 'g':
        case 'G': ask_address(); break;
        case 'r':
        case 'R': {
            int64_t old_top = top;
            static char address[ADDRESS_SIZE];

            copy_text(address, sizeof(address), current()->address);
            if (load(address)) {
                top = limit(old_top, last_top());
            }
            break;
        }
        case '?':
        case 'h': visit(HELP); break;
        case 'q':
        case 'Q':
        case 3: return false;
        // it stops loading, and a moment too late it must not close everything
        case KEY_ESCAPE: say("Press q to quit.", "", false); break;
    }
    return true;
}

int main(int argc, char** argv) {
    static char address[ADDRESS_SIZE];

    if (argc > 2) {
        print("Usage: browser [address]\n");
        return 1;
    }
    if (!start_screen()) {
        print("The browser needs Folf-OS 1.1 or newer. To get it, type \"update\".\n");
        return 1;
    }
    if (columns < MIN_COLUMNS || rows < MIN_ROWS) {
        print("This window is too small for the browser.\n");
        return 1;
    }
    if (!get_memory()) {
        print("There is not enough memory for the browser.\n");
        return 1;
    }

    visit(HELP);
    if (argc == 2) {
        if (complete_address(argv[1], address)) {
            visit(address);
        } else {
            say("That address is too long.", "", true);
        }
    }

    int key;
    do {
        draw();
        key = read_any_key();
        if (key != KEY_CHANGED) {
            message[0] = '\0';
        }
    } while (handle_key(key));

    clear_screen();
    return 0;
}
