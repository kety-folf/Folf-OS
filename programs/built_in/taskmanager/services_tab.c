#include "services_tab.h"
#include "../../lib/dialog.h"
#include "../../lib/files.h"
#include "../../lib/services.h"
#include "../../lib/words.h"

#define KEY_START 1500
#define KEY_SWITCH 1501
#define KEY_LOG 1502
#define KEY_EDIT 1503
#define KEY_NEW 1504
#define KEY_REMOVE 1505
#define KEY_FIRST_SERVICE 1600
#define TEXT_SIZE 120
#define STATE_COLUMN 20
#define START_COLUMN 30
#define MESSAGE_COLUMN 37
#define WIDE 60 // columns that all buttons need

static struct ServiceInfo services[SERVICES_MOST];
static int count;
static char chosen[SERVICE_NAME_SIZE]; // empty if none is
static int top;
static int shown = 1;
static bool can_change;
static char message[TEXT_SIZE];

static int find_chosen() { // or -1
    for (int i = 0; i < count; i++) {
        if (strcmp(services[i].name, chosen) == 0) {
            return i;
        }
    }
    return -1;
}

static void choose(int number) {
    if (count == 0) {
        return;
    }
    number = number >= count ? count - 1 : number < 0 ? 0 : number;
    memcpy(chosen, services[number].name, sizeof(chosen));
    top = number < top ? number : number >= top + shown ? number - shown + 1 : top;
}

void services_tab_update() {
    count = services_list(services);
    if (find_chosen() < 0) {
        chosen[0] = '\0';
    }
}

void services_tab_open(bool is_allowed) {
    can_change = is_allowed;
    message[0] = '\0';
    services_tab_update();
}

static bool is_going(const struct ServiceInfo* service) {
    return service->state == SERVICE_RUNNING || service->state == SERVICE_WAITING;
}

// ---- Drawing ----

static void draw_service(const struct ServiceInfo* service, int row) {
    static const char* const states[] = { "Stopped", "Waiting", "Running", "Stopping", "Failed" };
    static const uint32_t colors[] = { PAINT_WEAK, PAINT_TEXT, 0x007000, PAINT_TEXT, 0xB00000 };
    bool is_chosen = strcmp(service->name, chosen) == 0;
    uint32_t color = is_chosen ? PAINT_LIGHT : PAINT_TEXT;
    int y = row * CELL_HEIGHT;

    if (is_chosen) {
        paint_fill(CELL_WIDTH, y, paint_width - 2 * CELL_WIDTH, CELL_HEIGHT, PAINT_CHOSEN);
    }
    paint_text_in(2 * CELL_WIDTH, y, (STATE_COLUMN - 3) * CELL_WIDTH, service->name, color);
    paint_text(STATE_COLUMN * CELL_WIDTH, y, states[service->state <= SERVICE_FAILED ? service->state : 0],
        is_chosen ? PAINT_LIGHT : colors[service->state <= SERVICE_FAILED ? service->state : 0]);
    paint_text(START_COLUMN * CELL_WIDTH, y, service->starts_at_boot ? "On" : "Off", color);
    if (window_columns > MESSAGE_COLUMN + 2) {
        paint_text_in(MESSAGE_COLUMN * CELL_WIDTH, y, (window_columns - MESSAGE_COLUMN - 2) * CELL_WIDTH, service->message, color);
    }
}

static void draw_names(int row) {
    static const struct { const char* name; int start, end; } parts[] = {
        { "Name", 1, STATE_COLUMN - 1 }, { "State", STATE_COLUMN - 1, START_COLUMN - 1 },
        { "Boot", START_COLUMN - 1, MESSAGE_COLUMN }, { "", MESSAGE_COLUMN, 1000 },
    };

    for (int i = 0; i < 4; i++) {
        int end = parts[i].end < window_columns - 1 ? parts[i].end : window_columns - 1;

        if (end > parts[i].start) {
            paint_box(parts[i].start * CELL_WIDTH, row * CELL_HEIGHT - 3, (end - parts[i].start) * CELL_WIDTH, CELL_HEIGHT + 3, false);
            paint_text_in((parts[i].start + 1) * CELL_WIDTH, row * CELL_HEIGHT - 2, (end - parts[i].start - 1) * CELL_WIDTH, parts[i].name, PAINT_TEXT);
        }
    }
}

void services_tab_draw(int first_row) {
    bool is_wide = window_columns >= WIDE;
    int buttons = window_rows - (is_wide ? 2 : 4);
    int number = find_chosen();
    const struct ServiceInfo* service = number >= 0 ? &services[number] : NULL;
    bool is_enabled = can_change && service != NULL;

    shown = buttons - first_row - 3;
    shown = shown > 0 ? shown : 1;
    top = top > count - shown ? count - shown : top;
    top = top < 0 ? 0 : top;
    draw_names(first_row);
    paint_fill(CELL_WIDTH, (first_row + 1) * CELL_HEIGHT, paint_width - 2 * CELL_WIDTH, shown * CELL_HEIGHT, PAINT_LIGHT);
    for (int i = 0; i < shown && top + i < count; i++) {
        draw_service(&services[top + i], first_row + 1 + i);
        paint_spot(1, first_row + 1 + i, window_columns - 2, 1, KEY_FIRST_SERVICE + top + i);
    }

    const char* text = message[0] != '\0' ? message : service != NULL ? service->run : count == 0 ? "No services" : "";
    paint_text_in(2 * CELL_WIDTH, buttons * CELL_HEIGHT - 20, (window_columns - 4) * CELL_WIDTH, text, PAINT_TEXT);

    int column = paint_button(1, buttons, service != NULL && is_going(service) ? "Stop" : "Start", KEY_START, is_enabled);
    column = paint_button(column + 1, buttons, service != NULL && service->starts_at_boot ? "Turn off" : "Turn on", KEY_SWITCH, is_enabled);
    column = paint_button(column + 1, buttons, "Log", KEY_LOG, is_enabled);
    if (!is_wide) {
        buttons += 2;
        column = 0;
    }
    column = paint_button(column + 1, buttons, "Edit", KEY_EDIT, is_enabled);
    column = paint_button(column + 1, buttons, "Remove", KEY_REMOVE, is_enabled);
    paint_button(column + 1, buttons, "New", KEY_NEW, can_change);
}

// ---- Keys and clicks ----

static void change(enum ServiceAction action, const char* name, const char* line) {
    const char* problem = services_change(action, name, line);

    if (problem != NULL) {
        add_text(message, sizeof(message), name);
        add_text(message, sizeof(message), ": ");
        add_text(message, sizeof(message), problem);
    }
}

static void add() {
    char name[SERVICE_NAME_SIZE] = "";
    char line[SERVICE_LINE_SIZE] = "";

    if (dialog_ask_about("New service", "Name:", name, sizeof(name)) && dialog_ask_about(name, "Program and its arguments:", line, sizeof(line))) {
        change(SERVICE_ADD, name, line);
        if (message[0] == '\0') {
            memcpy(chosen, name, sizeof(chosen));
        }
    }
}

static void open_file(const char* name, const char* end) {
    char path[TEXT_SIZE] = "/boot/services/";

    add_text(path, sizeof(path), name);
    add_text(path, sizeof(path), end);
    if (!window_open("edit", path)) {
        add_text(message, sizeof(message), "There are too many windows.");
    }
}

static void change_chosen(int key, const struct ServiceInfo* service) {
    if (key == KEY_START) {
        change(is_going(service) ? SERVICE_STOP : SERVICE_START, service->name, NULL);
    } else if (key == KEY_SWITCH) {
        change(service->starts_at_boot ? SERVICE_TURN_OFF : SERVICE_TURN_ON, service->name, NULL);
    } else if (key == KEY_LOG || key == KEY_EDIT) {
        open_file(service->name, key == KEY_LOG ? ".log" : ".txt");
    } else if ((key == KEY_REMOVE || key == KEY_DELETE) && dialog_confirm(service->name, "Remove this service and its log?", "Remove")) {
        change(SERVICE_REMOVE, service->name, NULL);
    }
}

void services_tab_handle_key(int key) {
    int number = find_chosen();

    message[0] = '\0';
    switch (key) {
        case KEY_UP: choose(number - 1); return;
        case KEY_DOWN: choose(number + 1); return;
        case KEY_HOME: choose(0); return;
        case KEY_END: choose(count - 1); return;
        default: break;
    }
    if (key >= KEY_FIRST_SERVICE && key < KEY_FIRST_SERVICE + count) {
        choose(key - KEY_FIRST_SERVICE);
    } else if (can_change && key == KEY_NEW) {
        add();
    } else if (can_change && number >= 0) {
        struct ServiceInfo service = services[number]; // the list can change meanwhile

        change_chosen(key, &service);
    }
    services_tab_update();
}
