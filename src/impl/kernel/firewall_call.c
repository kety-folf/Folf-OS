#include "firewall_call.h"
#include "open_files.h"
#include "permissions.h"
#include "print.h"
#include "string.h"
#include "user_memory.h"

static bool may_change() {
    return permissions_is_portable() || permissions_is_admin();
}

int64_t firewall_call_get(uint64_t address, uint64_t size) {
    struct FirewallDetails details;

    size = size < sizeof(details) ? size : sizeof(details);
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memset(&details, 0, sizeof(details));
    details.may_change = may_change();
    details.num_blocked = firewall_get_blocked(details.blocked);
    details.firewall = *firewall_now();
    memcpy((void*) address, &details, size);
    return 0;
}

int64_t firewall_call_change(uint64_t address, uint64_t size) {
    struct Firewall firewall;

    if (size != sizeof(firewall)) {
        return PROBLEM_BAD_CALL;
    }
    if (!user_memory_check(address, size, false)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy(&firewall, (const void*) address, size);
    if (!may_change()) {
        return -(int64_t) FAT_NOT_ALLOWED;
    }
    return firewall_is_good(&firewall) ? -(int64_t) firewall_change(&firewall) : PROBLEM_BAD_CALL;
}

// ---- The command ----

static void print_all() {
    const struct Firewall* firewall = firewall_now();
    struct FirewallBlocked blocked[FIREWALL_MOST_BLOCKED];
    int count = firewall_get_blocked(blocked);

    print_str(firewall->is_on ? "The firewall is on. " : "The firewall is off: everything is allowed.\n");
    if (firewall->is_on) {
        print_str(firewall->answers_ping ? "Pings are answered.\n" : "Pings are not answered.\n");
    }
    for (uint32_t i = 0; i < firewall->num_rules; i++) {
        char text[FIREWALL_TEXT_SIZE];

        firewall_write_rule(&firewall->rules[i], text);
        print_str(i < 9 ? " " : "");
        print_number(i + 1);
        print_str("  ");
        print_str(text);
        print_char('\n');
    }
    if (count > 0) {
        print_str("Blocked lately:\n");
    }
    for (int i = 0; i < count; i++) {
        char address[NET_ADDRESS_TEXT_SIZE];

        net_write_address(blocked[i].address, address);
        print_str(blocked[i].protocol == FIREWALL_TCP ? "  tcp " : "  udp ");
        print_number(blocked[i].port);
        print_str(blocked[i].is_outgoing ? " to " : " from ");
        print_str(address);
        print_str(", ");
        print_number(blocked[i].count);
        print_str(blocked[i].count == 1 ? " time\n" : " times\n");
    }
}

static void print_wrong(const char* problem) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str("firewall: ");
    print_str(problem);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static void print_usage() {
    print_str("firewall on | off\n"
        "firewall ping on | off       answer pings\n"
        "firewall allow tcp 22        let others in on a port\n"
        "firewall allow udp 5000-5010 from 192.168.1.0/24\n"
        "firewall block tcp 25        programs here can't go there\n"
        "firewall block to 203.0.113.5\n"
        "firewall remove 1            the number that firewall shows\n");
}

// "on" or "off"
static bool read_choice(const char* word, uint32_t* choice) {
    bool is_on = word != NULL && strcmp(word, "on") == 0;

    *choice = is_on;
    return is_on || (word != NULL && strcmp(word, "off") == 0);
}

static bool read_number(const char* text, uint32_t* number) {
    *number = 0;
    for (; text != NULL && *text >= '0' && *text <= '9' && *number < 1000; text++) {
        *number = *number * 10 + (*text - '0');
    }
    return text != NULL && *text == '\0' && *number > 0;
}

// NULL if it was understood, and otherwise what is wrong.
static const char* change(struct Firewall* firewall, const char* what, const char* rest) {
    uint32_t number;

    if (strcmp(what, "ping") == 0) {
        return read_choice(rest, &firewall->answers_ping) ? NULL : "say on or off";
    }
    if (strcmp(what, "remove") == 0) {
        if (!read_number(rest, &number) || number > firewall->num_rules) {
            return "there is no rule with that number";
        }
        firewall->num_rules--;
        for (uint32_t i = number - 1; i < firewall->num_rules; i++) {
            firewall->rules[i] = firewall->rules[i + 1];
        }
        return NULL;
    }

    char text[FIREWALL_TEXT_SIZE];
    size_t length = strlen(what);
    struct FirewallRule rule;
    if (rest == NULL || length + 1 + strlen(rest) >= sizeof(text)) {
        return "that isn't a rule like allow tcp 22";
    }
    memcpy(text, what, length);
    text[length] = ' ';
    memcpy(text + length + 1, rest, strlen(rest) + 1);
    if (!firewall_read_rule(text, &rule)) {
        return "that isn't a rule like allow tcp 22";
    }
    for (uint32_t i = 0; i < firewall->num_rules; i++) {
        if (firewall_is_same_rule(&firewall->rules[i], &rule)) {
            return "there is such a rule already";
        }
    }
    if (firewall->num_rules == FIREWALL_MOST_RULES) {
        return "there are too many rules";
    }
    firewall->rules[firewall->num_rules++] = rule;
    return NULL;
}

void command_firewall(char* what, char* rest) {
    struct Firewall firewall = *firewall_now();
    const char* problem = NULL;

    if (what == NULL) {
        print_all();
        return;
    }
    if (strcmp(what, "help") == 0) {
        print_usage();
        return;
    }
    if (!may_change()) {
        problem = "only an admin can change it";
    } else if (!read_choice(what, &firewall.is_on)) {
        firewall.is_on = firewall_now()->is_on;
        problem = change(&firewall, what, rest);
    }
    if (problem == NULL) {
        enum FatResult result = firewall_change(&firewall);

        problem = result != FAT_OK ? fat_error(result) : NULL;
    }
    if (problem != NULL) {
        print_wrong(problem);
        print_str("Type firewall help to see what it can do.\n");
        return;
    }
    print_all();
}
