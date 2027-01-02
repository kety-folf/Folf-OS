#include "../lib/computer.h"
#include "../lib/paint.h"
#include "../lib/words.h"
#include "../lib/dialog.h"
#include "taskmanager/services_tab.h"

// Shows which programs run and what they use, and ends them. A part of Folf-OS.

#define KEY_END_PROGRAM 1000
#define KEY_FIRST_ORDER 1010
#define KEY_FIRST_ROW 1100
#define KEY_FIRST_TAB 1400

#define SHOW_TIME 1000 // ms between measuring
#define GRAPH_ROWS 5
#define TAB_ROWS 2
#define LIST_ROW (9 + TAB_ROWS) // where the names of the columns are
#define MOST_PAST 160 // as many as the widest window has room for
#define GRAPH_STEP 4 // pixels for each time
#define TEXT_SIZE 120

enum Order {
    ORDER_NAME,
    ORDER_PROCESSOR,
    ORDER_MEMORY,
    ORDER_THREADS,
    ORDER_TIME,
};

struct Row {
    uint32_t id; // 0 for Folf-OS itself
    bool is_you;
    bool is_linux;
    uint32_t threads;
    uint32_t share; // of all processors, in tenths of a percent
    uint64_t memory;
    uint64_t time;
    char name[24];
};

static struct ComputerDetails computer;
static struct RunningProgram programs[COMPUTER_MOST_PROGRAMS];
static int num_programs;
static struct RunningProgram old_programs[COMPUTER_MOST_PROGRAMS]; // from the last time
static int num_old;
static uint64_t old_cycles;
static uint64_t old_rest[COMPUTER_MOST_PROCESSORS];

static struct Row rows[COMPUTER_MOST_PROGRAMS + 1];
static int num_rows;
static uint32_t total_share;
static uint16_t past_shares[MOST_PAST]; // the newest one first
static uint16_t past_memory[MOST_PAST]; // also in tenths of a percent
static int num_past;

static enum Order order = ORDER_NAME;
static uint32_t chosen_id;
static uint32_t ending_id; // one that was asked to end
static int top;
static char message[TEXT_SIZE];
static bool is_services; // the tab

// ---- Measuring ----

static uint32_t get_share(uint64_t part, uint64_t all) {
    uint64_t share = all > 0 ? part * 1000 / all : 0;

    return share < 1000 ? share : 1000;
}

// How much a program did since the last time. New ones start at 0.
static uint64_t get_new_work(const struct RunningProgram* program) {
    for (int i = 0; i < num_old; i++) {
        if (old_programs[i].id == program->id) {
            return program->work > old_programs[i].work ? program->work - old_programs[i].work : 0;
        }
    }
    return program->work;
}

// The parts of Folf-OS are one row, which also has all memory that no program has.
static void make_rows(uint64_t cycles) {
    uint64_t memory = computer.memory - computer.memory_free;
    uint64_t system_work = 0;

    num_rows = 1;
    rows[0] = (struct Row) { .id = 0, .time = computer.time_on, .name = "Folf-OS" };
    for (int i = 0; i < num_programs; i++) {
        const struct RunningProgram* program = &programs[i];
        uint64_t work = get_new_work(program);

        memory -= program->memory < memory ? program->memory : memory;
        if (program->is_system) {
            system_work += work;
            rows[0].threads++;
            continue;
        }
        struct Row* row = &rows[num_rows++];
        *row = (struct Row) {
            .id = program->id,
            .is_you = program->is_you,
            .is_linux = program->is_linux,
            .threads = program->threads,
            .share = get_share(work, cycles),
            .memory = program->memory,
            .time = program->time,
        };
        memcpy(row->name, program->name, sizeof(row->name));
    }
    rows[0].memory = memory;
    rows[0].share = get_share(system_work, cycles);
}

static void add_past(uint16_t past[MOST_PAST], uint32_t value) {
    memmove(past + 1, past, (MOST_PAST - 1) * sizeof(past[0]));
    past[0] = value;
}

static void measure() {
    memcpy(old_programs, programs, sizeof(programs));
    num_old = num_programs;
    computer_details(&computer);
    num_programs = computer_programs(programs);

    uint64_t cycles = (computer.cycles - old_cycles) * computer.processors;
    uint64_t rest = 0;
    for (uint32_t i = 0; i < computer.processors && i < COMPUTER_MOST_PROCESSORS; i++) {
        rest += computer.rest[i] > old_rest[i] ? computer.rest[i] - old_rest[i] : 0;
        old_rest[i] = computer.rest[i];
    }
    bool is_first = old_cycles == 0;
    old_cycles = computer.cycles;
    make_rows(cycles);
    if (is_first) {
        for (int i = 0; i < num_rows; i++) {
            rows[i].share = 0; // only the next time is there something to compare with
        }
        return;
    }
    total_share = 1000 - get_share(rest, cycles);
    add_past(past_shares, total_share);
    add_past(past_memory, get_share(computer.memory - computer.memory_free, computer.memory));
    num_past += num_past < MOST_PAST;
}

// ---- The order ----

static char small_letter(char letter) {
    return letter >= 'A' && letter <= 'Z' ? letter + 'a' - 'A' : letter;
}

static int compare_names(const struct Row* a, const struct Row* b) {
    for (size_t i = 0; i < sizeof(a->name); i++) {
        int difference = (uint8_t) small_letter(a->name[i]) - (uint8_t) small_letter(b->name[i]);

        if (difference != 0 || a->name[i] == '\0') {
            return difference;
        }
    }
    return 0;
}

static uint64_t get_value(const struct Row* row) {
    switch (order) {
        case ORDER_PROCESSOR: return row->share;
        case ORDER_MEMORY: return row->memory;
        case ORDER_THREADS: return row->threads;
        case ORDER_TIME: return row->time;
        default: return 0;
    }
}

static bool is_before(const struct Row* a, const struct Row* b) {
    if (a->id == 0 || b->id == 0) {
        return a->id == 0; // always at the top
    }
    if (get_value(a) != get_value(b)) {
        return get_value(a) > get_value(b);
    }
    int names = compare_names(a, b);
    return names != 0 ? names < 0 : a->id < b->id;
}

static void sort() {
    for (int i = 1; i < num_rows; i++) {
        struct Row row = rows[i];
        int place = i;

        for (; place > 0 && is_before(&row, &rows[place - 1]); place--) {
            rows[place] = rows[place - 1];
        }
        rows[place] = row;
    }
}

static int find_row(uint32_t id) { // or -1
    for (int i = 0; i < num_rows; i++) {
        if (rows[i].id == id) {
            return i;
        }
    }
    return -1;
}

static int rows_shown() {
    int count = window_rows - LIST_ROW - 4;

    return count > 0 ? count : 1;
}

static bool can_end() {
    int row = find_row(chosen_id);

    return row > 0 && !rows[row].is_you;
}

// ---- Drawing ----

static void add_share(char* text, size_t size, uint32_t share) {
    add_number(text, size, share / 10);
    add_text(text, size, ".");
    add_number(text, size, share % 10);
    add_text(text, size, "%");
}

static void draw_graph(int x, int width, const char* text, const uint16_t past[MOST_PAST]) {
    int y = (2 + TAB_ROWS) * CELL_HEIGHT;
    int height = GRAPH_ROWS * CELL_HEIGHT;

    paint_text_in(x, (1 + TAB_ROWS) * CELL_HEIGHT - 4, width, text, PAINT_TEXT);
    paint_box(x, y, width, height, true);
    paint_fill(x + 1, y + 1, width - 2, height - 2, PAINT_TEXT);
    for (int i = 1; i < 4; i++) {
        paint_fill(x + 1, y + height * i / 4, width - 2, 1, 0x303030);
    }
    for (int i = 0; i < num_past && (i + 1) * GRAPH_STEP < width - 2; i++) {
        int bar = (height - 2) * past[i] / 1000;

        bar = bar > 0 ? bar : 1;
        paint_fill(x + width - 1 - (i + 1) * GRAPH_STEP, y + height - 1 - bar, GRAPH_STEP, bar, 0xD86A28);
    }
}

static void draw_graphs() {
    int width = (paint_width - 3 * CELL_WIDTH) / 2;
    char text[TEXT_SIZE] = "Processor ";

    add_share(text, sizeof(text), total_share);
    draw_graph(CELL_WIDTH, width, text, past_shares);
    text[0] = '\0';
    add_text(text, sizeof(text), "Memory ");
    add_size(text, sizeof(text), computer.memory - computer.memory_free);
    add_text(text, sizeof(text), " of ");
    add_size(text, sizeof(text), computer.memory);
    draw_graph(2 * CELL_WIDTH + width, width, text, past_memory);
}

// Each column ends here, counted from the right side.
static const struct { const char* name; int columns; } columns[] = {
    { "Name", 0 }, { "Processor", 11 }, { "Memory", 10 }, { "Threads", 9 }, { "Time", 16 },
};
#define NUM_COLUMNS 5

static int column_start(int number) {
    int start = window_columns - 1;

    for (int i = NUM_COLUMNS - 1; i >= number && i > 0; i--) {
        start -= columns[i].columns;
    }
    return number == 0 ? 1 : start;
}

static int column_end(int number) {
    return number + 1 < NUM_COLUMNS ? column_start(number + 1) : window_columns - 1;
}

static void draw_right(int number, int y, const char* text, uint32_t color) {
    paint_text((column_end(number) - 1 - (int) strlen(text)) * CELL_WIDTH, y, text, color);
}

static void draw_row(const struct Row* row, int y) {
    bool is_chosen = row->id == chosen_id && row->id != 0;
    uint32_t color = is_chosen ? PAINT_LIGHT : PAINT_TEXT;
    char text[32] = "";
    char name[40] = "";

    if (is_chosen) {
        paint_fill(CELL_WIDTH, y, paint_width - 2 * CELL_WIDTH, CELL_HEIGHT, PAINT_CHOSEN);
    }
    add_text(name, sizeof(name), row->name);
    add_text(name, sizeof(name), row->is_linux ? " (Linux)" : row->is_you ? " (this)" : "");
    paint_text_in(2 * CELL_WIDTH, y, (column_start(1) - 2) * CELL_WIDTH, name, color);
    add_share(text, sizeof(text), row->share);
    draw_right(1, y, text, color);
    text[0] = '\0';
    add_size(text, sizeof(text), row->memory);
    draw_right(2, y, text, color);
    text[0] = '\0';
    add_number(text, sizeof(text), row->threads);
    draw_right(3, y, text, color);
    text[0] = '\0';
    add_time(text, sizeof(text), row->time);
    draw_right(4, y, text, color);
}

static void draw_list() {
    int y = LIST_ROW * CELL_HEIGHT;

    for (int i = 0; i < NUM_COLUMNS; i++) {
        int start = column_start(i);
        int width = column_end(i) - start;

        paint_box(start * CELL_WIDTH, y - 3, width * CELL_WIDTH, CELL_HEIGHT + 3, order == (enum Order) i);
        if (i == 0) {
            paint_text((start + 1) * CELL_WIDTH, y - 2, columns[i].name, PAINT_TEXT);
        } else {
            draw_right(i, y - 2, columns[i].name, PAINT_TEXT);
        }
        paint_spot(start, LIST_ROW, width, 1, KEY_FIRST_ORDER + i);
    }
    paint_fill(CELL_WIDTH, y + CELL_HEIGHT, paint_width - 2 * CELL_WIDTH, rows_shown() * CELL_HEIGHT, PAINT_LIGHT);
    for (int i = 0; i < rows_shown() && top + i < num_rows; i++) {
        draw_row(&rows[top + i], y + (1 + i) * CELL_HEIGHT);
        paint_spot(1, LIST_ROW + 1 + i, window_columns - 2, 1, KEY_FIRST_ROW + top + i);
    }
}

static void draw_tabs() {
    static const char* const names[2] = { "Programs", "Services" };
    int column = 1;

    paint_fill(0, TAB_ROWS * CELL_HEIGHT - 4, paint_width, 1, PAINT_SHADOW);
    for (int i = 0; i < 2; i++) {
        bool is_open = is_services == (i == 1);
        int columns = strlen(names[i]) + 2;
        int y = is_open ? 4 : 7;

        paint_box(column * CELL_WIDTH, y, columns * CELL_WIDTH, TAB_ROWS * CELL_HEIGHT - 3 - y, false);
        if (is_open) { // nothing is between it and what is below
            paint_fill(column * CELL_WIDTH + 1, TAB_ROWS * CELL_HEIGHT - 5, columns * CELL_WIDTH - 2, 2, PAINT_FACE);
        }
        paint_text((column + 1) * CELL_WIDTH, y + 4, names[i], PAINT_TEXT);
        paint_spot(column, 0, columns, TAB_ROWS, KEY_FIRST_TAB + i);
        column += columns;
    }
}

static void draw_programs() {
    int last = num_rows - rows_shown();
    char text[TEXT_SIZE] = "";

    top = top > last ? last : top;
    top = top < 0 ? 0 : top;
    draw_graphs();
    draw_list();

    int column = paint_button(1, window_rows - 2, ending_id != 0 && ending_id == chosen_id ? "Force it to end" : "End program", KEY_END_PROGRAM, can_end());
    if (message[0] != '\0') {
        add_text(text, sizeof(text), message);
    } else {
        add_number(text, sizeof(text), num_rows - 1);
        add_text(text, sizeof(text), num_rows == 2 ? " program" : " programs");
        add_text(text, sizeof(text), ", on for ");
        add_time(text, sizeof(text), computer.time_on);
    }
    paint_text_in((column + 2) * CELL_WIDTH, window_rows * CELL_HEIGHT - 24, paint_width - (column + 3) * CELL_WIDTH, text, PAINT_TEXT);
}

// Everything, but without showing it
static void draw_window() {
    paint_forget_spots();
    paint_fill(0, 0, paint_width, paint_height, PAINT_FACE);
    draw_tabs();
    if (is_services) {
        services_tab_draw(TAB_ROWS + 1);
    } else {
        draw_programs();
    }
}

static void draw() {
    draw_window();
    paint_show();
}

// ---- Keys and clicks ----

static void choose(int number) {
    if (num_rows < 2) {
        return;
    }
    number = number >= num_rows ? num_rows - 1 : number < 1 ? 1 : number; // not Folf-OS itself
    chosen_id = rows[number].id;
    top = number < top ? number : number >= top + rows_shown() ? number - rows_shown() + 1 : top;
    top = number == 1 ? 0 : top;
}

static void end_chosen() {
    int row = find_row(chosen_id);

    message[0] = '\0';
    if (row < 0 || !can_end()) {
        return;
    }
    add_text(message, sizeof(message), rows[row].name);
    if (!computer_end_program(chosen_id, ending_id == chosen_id)) {
        add_text(message, sizeof(message), " has already ended.");
        return;
    }
    add_text(message, sizeof(message), " was asked to end.");
    ending_id = chosen_id;
}

// The rows have changed, so what was chosen may be gone.
static void update() {
    measure();
    sort();
    if (chosen_id != 0 && find_row(chosen_id) < 0) {
        chosen_id = 0;
    }
    if (ending_id != 0 && find_row(ending_id) < 0) {
        ending_id = 0;
        message[0] = '\0';
        add_text(message, sizeof(message), "It has ended.");
    }
}

static void open_tab(bool wants_services) {
    is_services = wants_services;
    message[0] = '\0';
    if (is_services) {
        services_tab_open(computer.is_admin && computer.user[0] != '\0');
    }
}

// Returns true if it was one of the keys that work in both tabs.
static bool handle_common_key(int key) {
    switch (key) {
        case KEY_ESCAPE: case 'q': exit(0);
        case KEY_CHANGED:
            if (!paint_start()) {
                exit(1);
            }
            return true;
        case KEY_LEFT: case KEY_FIRST_TAB: open_tab(false); return true;
        case KEY_RIGHT: case KEY_FIRST_TAB + 1: open_tab(true); return true;
        default: return false;
    }
}

static void handle_key(int key) {
    int row = find_row(chosen_id);

    row = chosen_id == 0 ? 0 : row;
    switch (key) {
        case KEY_END_PROGRAM: case KEY_DELETE: end_chosen(); return;
        case KEY_UP: choose(row - 1); break;
        case KEY_DOWN: choose(row + 1); break;
        case KEY_PAGE_UP: choose(row - rows_shown()); break;
        case KEY_PAGE_DOWN: choose(row + rows_shown()); break;
        case KEY_HOME: choose(1); break;
        case KEY_END: choose(num_rows - 1); break;
        case '\t':
            order = (order + 1) % NUM_COLUMNS;
            sort();
            break;
        default:
            if (key >= KEY_FIRST_ORDER && key < KEY_FIRST_ORDER + NUM_COLUMNS) {
                order = key - KEY_FIRST_ORDER;
                sort();
            } else if (key > KEY_FIRST_ROW && key < KEY_FIRST_ROW + num_rows) {
                chosen_id = rows[key - KEY_FIRST_ROW].id;
            } else {
                chosen_id = key == KEY_FIRST_ROW ? 0 : chosen_id;
            }
    }
    message[0] = '\0';
}

int main() {
    int width;
    int height;

    if (!desktop_get_size(&width, &height) || !window_start() || !paint_start()) {
        print("The task manager only works on the desktop. Here, type: tasks\n");
        return 1;
    }
    dialog_start(draw_window);
    update();
    sleep_ms(100);
    update();
    uint64_t next = time_ms() + SHOW_TIME;
    while (true) {
        uint64_t now = time_ms();

        if (now >= next) {
            update();
            if (is_services) {
                services_tab_update();
            }
            next = now + SHOW_TIME;
        }
        draw();
        now = time_ms();
        int key = now < next ? paint_read_key_within(next - now) : 0;
        if (key == 0 || handle_common_key(key)) {
            continue;
        }
        if (is_services) {
            services_tab_handle_key(key);
        } else {
            handle_key(key);
        }
    }
}
