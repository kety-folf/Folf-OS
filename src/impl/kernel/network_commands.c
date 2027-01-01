#include "network_commands.h"
#include "keyboard.h"
#include "net.h"
#include "pci.h"
#include "print.h"
#include "timer.h"

#include <stddef.h>

#define NUM_PINGS 4

static void print_problem(const char* name, enum NetResult result) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(name);
    print_str(": ");
    print_str(net_error(result));
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static void print_hex(uint32_t value, int digits) {
    for (int i = digits - 1; i >= 0; i--) {
        print_char("0123456789abcdef"[(value >> (4 * i)) & 15]);
    }
}

static void print_address(uint32_t address) {
    if (address == 0) {
        print_str("none");
        return;
    }

    for (int i = 3; i >= 0; i--) {
        print_number((address >> (8 * i)) & 255);
        if (i > 0) {
            print_char('.');
        }
    }
}

static bool connect() {
    if (net_card() != NULL && net_settings.address == 0) {
        print_str("Connecting...\n");
    }

    enum NetResult result = net_connect();
    if (result != NET_OK) {
        print_problem("Network", result);
    }

    return result == NET_OK;
}

void command_net(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;
    struct NetworkCard* card = net_card();

    if (card != NULL) {
        print_str("Card:         ");
        print_str(card->name);
        print_str("\nCard address: ");
        for (int i = 0; i < 6; i++) {
            print_hex(card->mac[i], 2);
            print_str(i < 5 ? ":" : "\n");
        }
    }

    if (!connect()) {
        return;
    }

    print_str("Address:      ");
    print_address(net_settings.address);
    print_str("\nMask:         ");
    print_address(net_settings.mask);
    print_str("\nGateway:      ");
    print_address(net_settings.gateway);
    print_str("\nName server:  ");
    print_address(net_settings.name_server);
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
    uint32_t address;
    int answers = 0;

    if (!connect()) {
        return;
    }

    enum NetResult result = net_find_address(name, &address);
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
