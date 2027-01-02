#include "ask.h"
#include "firewall.h"
#include "pages.h"
#include "window.h"
#include "words.h"

#define TITLE "Settings - firewall"
#define FIRST_ROW 4 // of the list
#define ROWS_BELOW 5 // for the buttons and the message
#define KEY_FIRST_LINE 1000
#define TEXT_SIZE 120

// The list shows the rules, and then what was blocked lately.
static struct FirewallDetails details;
static char message[TEXT_SIZE];
static int chosen;
static int first_shown;

static void say(const char* first, const char* second) {
    message[0] = '\0';
    add_text(message, sizeof(message), first);
    add_text(message, sizeof(message), second);
}

static int num_rules() {
    return details.firewall.num_rules;
}

static int num_lines() {
    return num_rules() + (int) details.num_blocked;
}

static const struct FirewallBlocked* get_blocked(int line) {
    return line >= num_rules() && line < num_lines() ? &details.blocked[line - num_rules()] : NULL;
}

// ---- What is shown ----

static void write_blocked(const struct FirewallBlocked* blocked, char text[TEXT_SIZE]) {
    char address[NET_ADDRESS_TEXT_SIZE];

    net_write_address(blocked->address, address);
    text[0] = '\0';
    add_text(text, TEXT_SIZE, "Blocked: ");
    add_text(text, TEXT_SIZE, blocked->protocol == FIREWALL_TCP ? "tcp " : "udp ");
    add_number(text, TEXT_SIZE, blocked->port);
    add_text(text, TEXT_SIZE, blocked->is_outgoing ? " to " : " from ");
    add_text(text, TEXT_SIZE, address);
    if (blocked->count > 1) {
        add_text(text, TEXT_SIZE, ", ");
        add_number(text, TEXT_SIZE, blocked->count);
        add_text(text, TEXT_SIZE, " times");
    }
}

static void draw_list() {
    int rows = window_rows - FIRST_ROW - ROWS_BELOW;

    rows = rows > 1 ? rows : 1;
    chosen = chosen < num_lines() ? chosen : num_lines() - 1;
    chosen = chosen > 0 ? chosen : 0;
    if (chosen < first_shown) {
        first_shown = chosen;
    } else if (chosen >= first_shown + rows) {
        first_shown = chosen - rows + 1;
    }
    for (int i = first_shown; i < num_lines() && i < first_shown + rows; i++) {
        int row = FIRST_ROW + i - first_shown;
        enum Color background = i == chosen ? BLUE : BLACK;
        char text[TEXT_SIZE];

        if (i < num_rules()) {
            firewall_write_rule(&details.firewall.rules[i], text);
        } else {
            write_blocked(get_blocked(i), text);
        }
        window_row(row, "", WHITE, background);
        window_text(1, row, text, i < num_rules() ? WHITE : YELLOW, background);
        window_area(0, row, window_columns, 1, KEY_FIRST_LINE + i);
    }
    if (num_lines() == 0) {
        window_text(1, FIRST_ROW, "No rules. Nobody can come in, and programs can go anywhere.", LIGHT_GRAY, BLACK);
    }
}

static void draw() {
    const struct Firewall* firewall = &details.firewall;
    int row = window_rows - ROWS_BELOW + 1;

    window_clear(TITLE);
    window_text(1, 2, firewall->is_on ? "On: others can only come in where a rule allows it." : "Off: others can reach every program that waits for them.",
        firewall->is_on ? LIGHT_GREEN : YELLOW, BLACK);
    draw_list();
    int column = 1;
    if (details.may_change) {
        const struct FirewallBlocked* blocked = get_blocked(chosen);

        column = window_button(1, row, "On", 'o', firewall->is_on);
        column = window_button(column, row, "Off", 'x', !firewall->is_on);
        window_button(column, row, "Answer pings", 'p', firewall->answers_ping);
        row++;
        column = window_button(1, row, "Allow...", 'a', false);
        column = window_button(column, row, "Block...", 'b', false);
        if (chosen < num_rules()) {
            column = window_button(column, row, "Remove", 'r', false);
        } else if (blocked != NULL && !blocked->is_outgoing) {
            column = window_button(column, row, "Let it in", 'l', false);
        }
    }
    window_button(column, row, "Back", KEY_ESCAPE, false);
    if (message[0] != '\0') {
        window_row(window_rows - 1, message, YELLOW, BLACK);
    } else {
        window_row(window_rows - 1, details.may_change ? "Arrows choose a line. Esc goes back." : "Only admins can change this. Esc goes back.", LIGHT_GRAY, BLACK);
    }
    window_show();
}

// ---- What can be done ----

// False if something is wrong with it.
static bool change(const struct Firewall* firewall) {
    const char* problem = firewall_change(firewall);

    say(problem != NULL ? "Not saved: " : "Saved.", problem != NULL ? problem : "");
    firewall_details(&details);
    return problem == NULL;
}

static bool add_rule(const struct FirewallRule* rule) {
    struct Firewall firewall = details.firewall;

    for (uint32_t i = 0; i < firewall.num_rules; i++) {
        if (firewall_is_same_rule(&firewall.rules[i], rule)) {
            chosen = i;
            say("There is such a rule already.", "");
            return true;
        }
    }
    if (firewall.num_rules == FIREWALL_MOST_RULES) {
        say("There are too many rules.", "");
        return true;
    }
    firewall.rules[firewall.num_rules++] = *rule;
    if (!change(&firewall)) {
        return false;
    }
    chosen = num_rules() - 1;
    if (!details.firewall.is_on) {
        say("Saved. The firewall is off, so it does nothing yet.", "");
    }
    return true;
}

static void ask_rule(bool is_allow) {
    struct Field fields[3] = {
        { .name = "Port, like 22", .size = 12 },
        { .name = "tcp or udp, or empty", .size = 5 },
        { .name = is_allow ? "From (empty: all)" : "To (empty: all)", .size = FIELD_SIZE },
    };
    const char* title = is_allow ? "Let others in" : "Programs here can't go to";
    struct FirewallRule rule;
    int place = 0;

    message[0] = '\0';
    while (settings_ask_fields(TITLE, title, fields, 3, &place, message[0] != '\0' ? message : NULL)) {
        char text[TEXT_SIZE] = "";

        add_text(text, sizeof(text), is_allow ? "allow " : "block ");
        add_text(text, sizeof(text), fields[1].text);
        add_text(text, sizeof(text), " ");
        add_text(text, sizeof(text), fields[0].text);
        if (fields[2].text[0] != '\0') {
            add_text(text, sizeof(text), is_allow ? " from " : " to ");
            add_text(text, sizeof(text), fields[2].text);
        }
        if (!firewall_read_rule(text, &rule)) {
            say("Ports are like 22 or 8000-8010, addresses like 192.168.1.0/24.", "");
        } else if (add_rule(&rule)) {
            return;
        }
    }
    message[0] = '\0';
}

static void remove_rule() {
    struct Firewall firewall = details.firewall;

    firewall.num_rules--;
    for (uint32_t i = chosen; i < firewall.num_rules; i++) {
        firewall.rules[i] = firewall.rules[i + 1];
    }
    change(&firewall);
}

// Only for the computer that tried it
static void let_in(const struct FirewallBlocked* blocked) {
    struct FirewallRule rule = { .kind = FIREWALL_ALLOW, .protocols = blocked->protocol, .bits = 128,
        .first_port = blocked->port, .last_port = blocked->port, .address = blocked->address };

    add_rule(&rule);
}

static void change_choice(int key) {
    struct Firewall firewall = details.firewall;

    if (key == 'p') {
        firewall.answers_ping = !firewall.answers_ping;
    } else {
        firewall.is_on = key == 'o';
    }
    change(&firewall);
}

void firewall_show() {
    message[0] = '\0';
    chosen = first_shown = 0;
    while (true) {
        firewall_details(&details);
        draw();
        int key = window_read_key();

        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        message[0] = '\0';
        if (key == KEY_UP && chosen > 0) {
            chosen--;
        } else if (key == KEY_DOWN && chosen < num_lines() - 1) {
            chosen++;
        } else if (key >= KEY_FIRST_LINE && key < KEY_FIRST_LINE + num_lines()) {
            chosen = key - KEY_FIRST_LINE;
        } else if (!details.may_change) {
            continue;
        } else if (key == 'o' || key == 'x' || key == 'p') {
            change_choice(key);
        } else if (key == 'a' || key == 'b') {
            ask_rule(key == 'a');
        } else if (key == 'r' && chosen < num_rules()) {
            remove_rule();
        } else if (key == 'l' && get_blocked(chosen) != NULL && !get_blocked(chosen)->is_outgoing) {
            let_in(get_blocked(chosen));
        }
    }
}
