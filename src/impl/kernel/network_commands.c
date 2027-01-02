#include "network_commands.h"
#include "input.h"
#include "ip6.h"
#include "keyboard.h"
#include "net.h"
#include "network_setup.h"
#include "pci.h"
#include "permissions.h"
#include "print.h"
#include "string.h"
#include "timer.h"

#include <stddef.h>

#define NUM_PINGS 4

static void print_wrong(const char* name, const char* problem) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(name);
    print_str(": ");
    print_str(problem);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static void print_problem(const char* name, enum NetResult result) {
    print_wrong(name, net_error(result));
}

static void print_hex(uint32_t value, int digits) {
    for (int i = digits - 1; i >= 0; i--) {
        print_char("0123456789abcdef"[(value >> (4 * i)) & 15]);
    }
}

static void print_address(struct NetAddress address) {
    char text[NET_ADDRESS_TEXT_SIZE];

    net_write_address(address, text);
    print_str(net_is_none(address) ? "none" : text);
}

static bool connect() {
    if (net_card() != NULL && net_settings.address == 0 && !net_is_connected()) {
        print_str("Connecting...\n");
    }

    enum NetResult result = net_connect();
    if (result != NET_OK) {
        print_problem("Network", result);
    }

    return result == NET_OK;
}

static bool change_setup(const struct NetSetup* setup) {
    enum SetupProblem problem = network_setup_check(setup);
    enum FatResult result = problem == SETUP_FINE ? network_setup_change(setup) : FAT_OK;

    if (problem != SETUP_FINE || result != FAT_OK) {
        print_wrong("net", problem != SETUP_FINE ? network_setup_problem(problem) : fat_error(result));
        return false;
    }
    return true;
}

// What was there before stays if only Enter is pressed. False if it isn't an address.
static bool ask_address(const char* question, struct NetAddress* address) {
    char line[NET_ADDRESS_TEXT_SIZE];

    print_str(question);
    print_str(" (");
    print_address(*address);
    print_str("): ");
    input_read_line(line, sizeof(line));
    if (line[0] == '\0') {
        return true;
    }
    if (strcmp(line, "none") == 0) {
        *address = net_v4(0);
        return true;
    }
    if (!net_read_address(line, address)) {
        print_wrong(line, "not an address like 192.168.1.50");
        return false;
    }
    return true;
}

static bool ask_old_address(const char* question, uint32_t* number) {
    struct NetAddress address = net_v4(*number);

    if (!ask_address(question, &address)) {
        return false;
    }
    if (!net_is_none(address) && !net_is_v4(address)) {
        print_wrong(question, "not an address like 192.168.1.50");
        return false;
    }
    *number = net_v4_number(address);
    return true;
}

static bool ask_ip6(struct NetSetup* setup) {
    char line[NET_ADDRESS_TEXT_SIZE + 4];

    print_str("IPv6: auto, off or an address (");
    if (setup->ip6_mode == IP6_MANUAL) {
        print_address(setup->ip6_address);
        print_char('/');
        print_number(setup->ip6_bits);
    } else {
        print_str(setup->ip6_mode == IP6_OFF ? "off" : "auto");
    }
    print_str("): ");
    input_read_line(line, sizeof(line));
    if (line[0] != '\0' && !network_setup_read_ip6(line, setup)) {
        print_wrong(line, network_setup_problem(SETUP_BAD_IP6_ADDRESS));
        return false;
    }
    return setup->ip6_mode != IP6_MANUAL || ask_address("IPv6 router", &setup->ip6_router);
}

static bool set_manual() {
    struct NetSetup setup = net_setup;

    if (!setup.is_manual && net_settings.address != 0) {
        setup.address = net_settings.address; // a good start
        setup.mask = net_settings.mask;
        setup.gateway = net_settings.gateway;
    }
    if (net_is_none(setup.name_servers[0])) {
        setup.name_servers[0] = net_v4(net_settings.name_server);
        setup.name_servers[1] = net_v4(net_settings.other_name_server);
    }
    setup.is_manual = true;
    setup.mask = setup.mask != 0 ? setup.mask : 0xFFFFFF00;
    return ask_old_address("Address", &setup.address) && ask_old_address("Mask", &setup.mask)
        && ask_old_address("Router", &setup.gateway) && ask_ip6(&setup)
        && ask_address("DNS server", &setup.name_servers[0]) && ask_address("Second DNS server", &setup.name_servers[1])
        && change_setup(&setup);
}

static bool set_automatic() {
    struct NetSetup setup = { .is_manual = false };

    memcpy(setup.computer_name, net_setup.computer_name, sizeof(setup.computer_name));
    return change_setup(&setup);
}

static void print_ip6() {
    struct Ip6Details ip6;

    ip6_get_details(&ip6);
    print_str("\nIPv6:         ");
    print_address(ip6.address);
    if (!net_is_none(ip6.address)) {
        print_char('/');
        print_number(ip6.bits);
    } else if (ip6.is_taken) {
        print_str(", another computer has the chosen address");
    }
    if (!net_is_none(ip6.local)) {
        print_str("\nIPv6 local:   ");
        print_address(ip6.local);
    }
    if (!net_is_none(ip6.router)) {
        print_str("\nIPv6 router:  ");
        print_address(ip6.router);
    }
}

void command_net(char* what, char* unused) {
    struct NetworkCard* card = net_card();

    if (what != NULL) {
        bool is_manual = same_name(what, "manual");

        if (unused != NULL || (!is_manual && !same_name(what, "auto"))) {
            print_str("Usage: net, net auto, net manual\n");
            return;
        }
        if (!permissions_is_portable() && !permissions_is_admin()) {
            print_wrong("net", "only admins can change the network settings");
            return;
        }
        if (is_manual ? !set_manual() : !set_automatic()) {
            return;
        }
    }

    if (card != NULL) {
        print_str("Card:         ");
        print_str(card->name);
        print_str("\nCard address: ");
        for (int i = 0; i < 6; i++) {
            print_hex(card->mac[i], 2);
            print_str(i < 5 ? ":" : "\n");
        }
    }

    bool is_connected = connect();
    net_wait_for_ip6();
    if (!is_connected && !ip6_has_address()) {
        struct Ip6Details ip6;

        ip6_get_details(&ip6);
        if (!net_is_none(ip6.local)) {
            print_str("IPv6 local:   ");
            print_address(ip6.local);
            print_newline();
        }
        return;
    }

    print_str("Setup:        ");
    print_str(net_setup.is_manual ? "manual" : "automatic (DHCP)");
    print_str("\nAddress:      ");
    print_address(net_v4(net_settings.address));
    print_str("\nMask:         ");
    print_address(net_v4(net_settings.mask));
    print_str("\nRouter:       ");
    print_address(net_v4(net_settings.gateway));
    if (net_setup.ip6_mode != IP6_OFF) {
        print_ip6();
    }
    print_str("\nDNS servers:  ");
    struct NetAddress servers[NET_MOST_NAME_SERVERS];
    int count = net_name_servers(servers);
    for (int i = 0; i < count; i++) {
        print_str(i > 0 ? ", " : "");
        print_address(servers[i]);
    }
    if (count == 0) {
        print_str("none");
    }
    print_newline();
}

static void wait_until(uint64_t time) {
    while (timer_ms() < time) {
        timer_rest();
        net_poll();
    }
}

void command_ping(char* name, char* unused) {
    (void) unused;
    struct NetAddress address;
    enum NetResult result = NET_OK;
    int answers = 0;

    if (net_read_address(name, &address) && !net_is_v4(address)) {
        result = net_prepare(address);
    } else if (!connect()) {
        return;
    } else {
        result = net_find_address(name, &address);
    }
    if (result != NET_OK) {
        print_problem(name, result);
        return;
    }

    print_str("Pinging ");
    print_str(name);
    print_str(" (");
    print_address(address);
    print_str(")\n");

    keyboard_take_stop_key(); // forget earlier ones
    for (int i = 1; i <= NUM_PINGS && !keyboard_take_stop_key(); i++) {
        uint64_t start = timer_ms();
        uint32_t time;

        result = net_ping(address, i, &time);
        if (result == NET_OK) {
            print_str("Answer in ");
            if (time == 0) {
                print_str("less than 1");
            } else {
                print_number(time);
            }
            print_str(" ms\n");
            answers++;
        } else {
            print_problem(name, result);
        }

        // once a second, to be polite
        if (i < NUM_PINGS) {
            wait_until(start + 1000);
        }
    }

    print_number(answers);
    print_str(" of ");
    print_number(NUM_PINGS);
    print_str(" answered\n");
}

void command_hardware(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;
    struct PciDevice device;
    uint32_t position = 0;
    const char* last_name = NULL;
    int repeats = 0;

    // PCs have many identical devices, so only count those
    uint32_t last_id = 0;
    while (true) {
        bool found = pci_next(&position, &device);
        uint32_t id = (uint32_t) device.vendor << 16 | device.device;

        if (found && last_name != NULL && id == last_id) {
            repeats++;
            continue;
        }

        if (last_name != NULL) {
            print_hex(last_id >> 16, 4);
            print_char(':');
            print_hex(last_id & 0xFFFF, 4);
            print_str("  ");
            print_str(last_name);
            if (repeats > 1) {
                print_str(" x");
                print_number(repeats);
            }
            print_newline();
        }
        if (!found) {
            return;
        }

        last_name = pci_class_name(&device);
        last_id = id;
        repeats = 1;
    }
}
