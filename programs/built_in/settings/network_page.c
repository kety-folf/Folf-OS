#include "ask.h"
#include "network.h"
#include "pages.h"
#include "window.h"
#include "words.h"

#define TITLE "Settings - network"
#define TEXT_COLUMN 16
#define TEXT_SIZE 100
#define NUM_OLD_FIELDS 3 // only for IPv4
#define NUM_FIELDS 5

static struct NetworkDetails network;
static char message[TEXT_SIZE + 20];

static void say(const char* first, const char* second) {
    message[0] = '\0';
    add_text(message, sizeof(message), first);
    add_text(message, sizeof(message), second);
}

// ---- What is shown ----

static void add_line(int* row, const char* name, const char* text) {
    window_text(1, *row, name, LIGHT_GRAY, BLACK);
    window_text(TEXT_COLUMN, *row, text[0] != '\0' ? text : "None", WHITE, BLACK);
    ++*row;
}

static void add_address(int* row, const char* name, uint32_t address) {
    char text[NETWORK_ADDRESS_SIZE];

    network_write_address(address, text);
    add_line(row, name, text);
}

// As many in each line as fit
static void add_servers(int* row) {
    const char* name = "DNS";
    char text[TEXT_SIZE] = "";

    for (int i = 0; i < 4 && !net_is_none(network.dns[i]); i++) {
        char address[NET_ADDRESS_TEXT_SIZE];

        net_write_address(network.dns[i], address);
        if (text[0] != '\0' && (int) (strlen(text) + strlen(address)) + 2 >= window_columns - TEXT_COLUMN) {
            add_line(row, name, text);
            name = "";
            text[0] = '\0';
        }
        add_text(text, sizeof(text), text[0] != '\0' ? ", " : "");
        add_text(text, sizeof(text), address);
    }
    add_line(row, name, text);
}

static void add_ip6(int* row) {
    char text[TEXT_SIZE] = "";

    if (network.setup.ip6_mode == IP6_OFF) {
        add_line(row, "IPv6", "Off");
        return;
    }
    if (!net_is_none(network.ip6_address)) {
        net_write_address(network.ip6_address, text);
        add_text(text, sizeof(text), "/");
        add_number(text, sizeof(text), network.ip6_bits);
    } else if (network.is_ip6_taken) {
        add_text(text, sizeof(text), "Used by another computer");
    }
    add_line(row, "IPv6", text);
    if (!net_is_none(network.ip6_local)) {
        net_write_address(network.ip6_local, text);
        add_line(row, "IPv6 local", text);
    }
    if (!net_is_none(network.ip6_router)) {
        net_write_address(network.ip6_router, text);
        add_line(row, "IPv6 router", text);
    }
}

static void add_mac(int* row) {
    static const char digits[] = "0123456789ABCDEF";
    char text[18];

    for (int i = 0; i < 6; i++) {
        text[i * 3] = digits[network.number[i] >> 4];
        text[i * 3 + 1] = digits[network.number[i] & 15];
        text[i * 3 + 2] = i < 5 ? ':' : '\0';
    }
    add_line(row, "MAC address", text);
}

static void draw() {
    int row = 2;

    window_clear(TITLE);
    add_line(&row, "Card", network.card);
    if (network.card[0] != '\0') {
        add_line(&row, "Cable", network.has_cable ? "Connected" : "Not connected");
        add_mac(&row);
        add_line(&row, "Setup", network.setup.is_manual ? "Manual" : "Automatic (DHCP)");
        add_address(&row, "Address", network.address);
        add_address(&row, "Mask", network.mask);
        add_address(&row, "Router", network.router);
        add_ip6(&row);
        add_servers(&row);
    }
    add_line(&row, "Computer name", network.setup.computer_name);

    row++;
    int column = window_button(1, row, "Connect", 'c', false);
    if (network.may_change) {
        column = window_button(column, row, "Automatic", 'a', !network.setup.is_manual);
        column = window_button(column, row, "Manual...", 'm', network.setup.is_manual);
        row++;
        column = window_button(1, row, "IPv6...", '6', false);
        column = window_button(column, row, "DNS...", 'd', false);
        column = window_button(column, row, "Name...", 'n', false);
    }
    window_button(column, row, "Back", KEY_ESCAPE, false);
    if (message[0] != '\0') {
        window_row(window_rows - 1, message, YELLOW, BLACK);
    } else {
        window_row(window_rows - 1, network.may_change ? "C, A, M, 6, D and N work too. Esc goes back." : "Only admins can change this. Esc goes back.",
            LIGHT_GRAY, BLACK);
    }
    window_show();
}

// ---- What can be done ----

static void connect() {
    say("Connecting...", "");
    draw();
    const char* problem = network_connect();

    say(problem != NULL ? "No connection: " : "", problem != NULL ? problem : "");
    network_details(&network);
}

// False if something is wrong with it.
static bool change(const struct NetworkSetup* setup) {
    const char* problem = network_change(setup);

    if (problem != NULL) {
        say("Not saved: ", problem);
        return false;
    }
    network_details(&network);
    connect();
    if (message[0] == '\0') {
        say("Saved.", "");
    }
    return true;
}

// Empty is no address. False if it is something else.
static bool read_field(const struct Field* field, struct NetAddress* address) {
    *address = net_v4(0);
    if (field->text[0] == '\0' || net_read_address(field->text, address)) {
        return true;
    }
    say("Not an address: ", field->text);
    return false;
}

static bool read_old_field(const struct Field* field, uint32_t* address) {
    *address = 0;
    if (field->text[0] == '\0' || network_read_address(field->text, address)) {
        return true;
    }
    say("Not an IPv4 address: ", field->text);
    return false;
}

static struct Field make_field(const char* name, struct NetAddress address) {
    struct Field field = { .name = name, .size = NET_ADDRESS_TEXT_SIZE };

    if (!net_is_none(address)) {
        net_write_address(address, field.text);
    }
    return field;
}

static void ask_manual() {
    struct NetworkSetup setup = network.setup;
    uint32_t* const places[NUM_OLD_FIELDS] = { &setup.address, &setup.mask, &setup.router };
    static const char* const names[NUM_OLD_FIELDS] = { "Address", "Mask", "Router" };
    struct Field fields[NUM_FIELDS];
    int chosen = 0;

    if (!setup.is_manual && network.address != 0) {
        setup.address = network.address; // what works now is a good start
        setup.mask = network.mask;
        setup.router = network.router;
    }
    if (net_is_none(setup.dns[0])) {
        setup.dns[0] = network.dns[0];
        setup.dns[1] = network.dns[1];
    }
    setup.mask = setup.mask != 0 ? setup.mask : 0xFFFFFF00;
    setup.is_manual = true;
    for (int i = 0; i < NUM_OLD_FIELDS; i++) {
        fields[i] = (struct Field) { .name = names[i], .size = NETWORK_ADDRESS_SIZE };
        network_write_address(*places[i], fields[i].text);
    }
    fields[3] = make_field("DNS server", setup.dns[0]);
    fields[4] = make_field("Second DNS server", setup.dns[1]);
    while (settings_ask_fields(TITLE, "Manual setup", fields, NUM_FIELDS, &chosen, message[0] != '\0' ? message : NULL)) {
        int i = 0;

        while (i < NUM_FIELDS && (i < NUM_OLD_FIELDS ? read_old_field(&fields[i], places[i]) : read_field(&fields[i], &setup.dns[i - NUM_OLD_FIELDS]))) {
            i++;
        }
        if (i < NUM_FIELDS) {
            chosen = i;
        } else if (change(&setup)) {
            return;
        }
    }
    message[0] = '\0';
}

static void ask_ip6() {
    struct NetworkSetup setup = network.setup;
    struct Field fields[2] = { { .name = "Address/bits", .size = NETWORK_IP6_TEXT_SIZE }, make_field("Router", setup.ip6_router) };
    int chosen = 0;

    network_write_ip6(&setup, fields[0].text);
    while (settings_ask_fields(TITLE, "IPv6 (empty: automatic, or off)", fields, 2, &chosen, message[0] != '\0' ? message : NULL)) {
        if (!network_read_ip6(fields[0].text, &setup)) {
            say("Not like 2001:db8::5/64: ", fields[0].text);
            chosen = 0;
        } else if (setup.ip6_mode != IP6_MANUAL || read_field(&fields[1], &setup.ip6_router)) {
            if (change(&setup)) {
                return;
            }
        }
    }
    message[0] = '\0';
}

static void ask_servers() {
    struct NetworkSetup setup = network.setup;
    struct Field fields[2] = { make_field("DNS server", setup.dns[0]), make_field("Second DNS server", setup.dns[1]) };
    const char* title = setup.is_manual ? "DNS servers" : "DNS servers (empty: those of the network)";
    int chosen = 0;

    while (settings_ask_fields(TITLE, title, fields, 2, &chosen, message[0] != '\0' ? message : NULL)) {
        if (read_field(&fields[0], &setup.dns[0]) && read_field(&fields[1], &setup.dns[1]) && change(&setup)) {
            return;
        }
    }
    message[0] = '\0';
}

static void ask_name() {
    struct NetworkSetup setup = network.setup;
    struct Field field = { .name = "Computer name", .size = NETWORK_NAME_SIZE };
    int chosen = 0;

    memcpy(field.text, setup.computer_name, sizeof(setup.computer_name));
    while (settings_ask_fields(TITLE, "The name that routers show", &field, 1, &chosen, message[0] != '\0' ? message : NULL)) {
        memcpy(setup.computer_name, field.text, sizeof(setup.computer_name));
        if (change(&setup)) {
            return;
        }
    }
    message[0] = '\0';
}

static void set_automatic() {
    struct NetworkSetup setup = network.setup;

    setup.is_manual = false;
    setup.address = setup.mask = setup.router = 0;
    setup.dns[0] = setup.dns[1] = net_v4(0);
    change(&setup);
}

void network_show() {
    message[0] = '\0';
    network_details(&network);
    if (network.address == 0 && net_is_none(network.ip6_address) && network.has_cable) {
        connect();
    }
    while (true) {
        draw();
        int key = window_read_key();

        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        message[0] = '\0';
        network_details(&network);
        if (key == 'c') {
            connect();
            if (message[0] == '\0') {
                say("Connected.", "");
            }
        } else if (!network.may_change) {
            continue;
        } else if (key == 'a') {
            set_automatic();
        } else if (key == 'm') {
            ask_manual();
        } else if (key == '6') {
            ask_ip6();
        } else if (key == 'd') {
            ask_servers();
        } else if (key == 'n') {
            ask_name();
        }
    }
}
