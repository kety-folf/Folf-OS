#include "background.h"
#include "computer.h"
#include "files.h"
#include "firewall.h"
#include "folder.h"
#include "mouse_options.h"
#include "network.h"
#include "settings/pages.h"
#include "sound.h"
#include "swap.h"
#include "words.h"

// Settings, a part of Folf-OS. "settings apply" only uses what was saved: the
// desktop runs that when it starts.

#define KEY_FIRST_PAGE 1000
#define FIRST_ROW 2
#define VALUE_COLUMN 16
#define VALUE_SIZE 60

static struct ComputerDetails computer;
static struct NetworkDetails network;

// ---- What each page is about ----

static void add_network(char* value) {
    if (network.card[0] == '\0') {
        add_text(value, VALUE_SIZE, "No card");
    } else if (!network.has_cable) {
        add_text(value, VALUE_SIZE, "No cable");
    } else if (network.address == 0 && !net_is_none(network.ip6_address)) {
        add_text(value, VALUE_SIZE, "IPv6");
    } else if (network.address == 0) {
        add_text(value, VALUE_SIZE, network.setup.is_manual ? "Manual" : "Automatic");
    } else {
        network_write_address(network.address, value);
    }
}

static void add_firewall(char* value) {
    static struct FirewallDetails details;

    add_text(value, VALUE_SIZE, !firewall_details(&details) ? "" : details.firewall.is_on ? "On" : "Off");
}

static void add_background(char* value) {
    static struct Background background;

    background_load(&background);
    add_text(value, VALUE_SIZE, background.picture[0] != '\0' ? path_name(background.picture) : "Color");
}

static void add_screen(char* value) {
    add_number(value, VALUE_SIZE, computer.screen_width);
    add_text(value, VALUE_SIZE, " x ");
    add_number(value, VALUE_SIZE, computer.screen_height);
}

static void add_swap(char* value) {
    struct SwapDetails details;

    if (swap_details(&details, false) && details.size != 0) {
        add_size(value, VALUE_SIZE, details.size);
    } else {
        add_text(value, VALUE_SIZE, "Off");
    }
}

static void add_mouse(char* value) {
    struct MouseOptions options;

    mouse_load(&options);
    add_text(value, VALUE_SIZE, "Speed ");
    add_number(value, VALUE_SIZE, options.speed);
    add_text(value, VALUE_SIZE, options.is_left_handed ? ", left-handed" : "");
}

static void add_sound(char* value) {
    struct SoundDetails details;

    if (!sound_details(&details) || !details.has_card) {
        add_text(value, VALUE_SIZE, "No sound card");
    } else if (details.is_muted) {
        add_text(value, VALUE_SIZE, "Off");
    } else {
        add_text(value, VALUE_SIZE, "Volume ");
        add_number(value, VALUE_SIZE, details.volume);
        add_text(value, VALUE_SIZE, "%");
    }
}

static void add_user(char* value) {
    add_text(value, VALUE_SIZE, computer.user[0] != '\0' ? computer.user : "None (portable)");
}

static void add_version(char* value) {
    add_text(value, VALUE_SIZE, "Version ");
    add_text(value, VALUE_SIZE, computer.version);
}

static void open_disks() {
    window_open("disks", "");
}

static void open_computer() {
    window_open("pcinfo", "");
}

static const struct {
    const char* name;
    char key;
    void (*add_value)(char* value); // or NULL
    void (*show)();
} pages[] = {
    { "Network", 'n', add_network, network_show },
    { "Firewall", 'f', add_firewall, firewall_show },
    { "Background", 'b', add_background, background_show },
    { "Screen size", 's', add_screen, screen_show },
    { "Swap file", 'w', add_swap, swap_show },
    { "Mouse", 'm', add_mouse, mouse_show },
    { "Sound", 'o', add_sound, sound_show },
    { "Users", 'u', add_user, users_show },
    { "Updates", 'v', add_version, updates_show },
    { "Disks", 'd', NULL, open_disks },
    { "PC info", 'p', NULL, open_computer },
};
#define NUM_PAGES (int) (sizeof(pages) / sizeof(pages[0]))

// ---- The list ----

static void draw(int chosen) {
    computer_details(&computer);
    network_details(&network);

    window_clear("Settings");
    for (int i = 0; i < NUM_PAGES; i++) {
        enum Color background = i == chosen ? BLUE : BLACK;
        char value[VALUE_SIZE] = "";

        if (pages[i].add_value != NULL) {
            pages[i].add_value(value);
        }
        window_row(FIRST_ROW + i, "", WHITE, background);
        window_text(1, FIRST_ROW + i, pages[i].name, WHITE, background);
        window_text(VALUE_COLUMN, FIRST_ROW + i, value, i == chosen ? WHITE : LIGHT_GRAY, background);
        window_area(0, FIRST_ROW + i, window_columns, 1, KEY_FIRST_PAGE + i);
    }
    window_row(window_rows - 1, "Arrows and Enter, or click. Q closes.", LIGHT_GRAY, BLACK);
    window_show();
}

int main(int argc, char** argv) {
    int chosen = 0;
    int width;
    int height;

    if (argc > 1 && strcmp(argv[1], "apply") == 0) {
        struct MouseOptions options;
        struct SoundOptions sound;

        mouse_load(&options);
        mouse_use(&options);
        sound_load(&sound);
        sound_use(&sound);
        return background_apply_saved() ? 0 : 1;
    }
    if (!desktop_get_size(&width, &height) || !window_start()) {
        print("Settings only works on the desktop. To start it, type: desktop\n");
        return 1;
    }
    while (true) {
        draw(chosen);
        int key = window_read_key();

        if (key == 'q' || key == KEY_ESCAPE) {
            return 0;
        }
        for (int i = 0; i < NUM_PAGES; i++) {
            if (key == pages[i].key || key == KEY_FIRST_PAGE + i) {
                chosen = i;
                key = '\n';
            }
        }
        if (key == '\n') {
            pages[chosen].show();
        } else if (key == KEY_UP && chosen > 0) {
            chosen--;
        } else if (key == KEY_DOWN && chosen < NUM_PAGES - 1) {
            chosen++;
        }
    }
}
