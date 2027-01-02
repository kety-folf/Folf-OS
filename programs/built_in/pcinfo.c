#include "../lib/computer.h"
#include "../lib/paint.h"
#include "../lib/sound.h"
#include "../lib/words.h"
#include "../lib/swap.h"

// Shows what this computer is made of, a part of Folf-OS. On the text screen it prints the
// same.

#define KEY_ROW_UP 1000
#define KEY_ROW_DOWN 1001
#define MOST_LINES 40
#define TEXT_SIZE 100
#define NAME_COLUMNS 18
#define TOP_ROWS 3
#define SHOW_TIME 1000 // ms until everything is shown again

struct Line {
    const char* name; // or a title, if there is no text
    char text[TEXT_SIZE];
};

static struct Line lines[MOST_LINES];
static int num_lines;
static int top; // the first line that is shown
static struct ComputerDetails computer;

// ---- What to show ----

// Returns an empty text, to put something in.
static char* add_line(const char* name) {
    struct Line* line = &lines[num_lines < MOST_LINES ? num_lines++ : MOST_LINES - 1];

    line->name = name;
    line->text[0] = '\0';
    return line->text;
}

static void add(const char* name, const char* text) {
    add_text(add_line(name), TEXT_SIZE, text);
}

// They call themselves by these names.
static const char* machine_name(const char* machine) {
    static const char* const names[][2] = {
        { "VMwareVMware", "VMware" },
        { "VBoxVBoxVBox", "VirtualBox" },
        { "TCGTCGTCGTCG", "QEMU" },
        { "KVMKVMKVM", "KVM" },
        { "Microsoft Hv", "Hyper-V" },
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(machine, names[i][0]) == 0) {
            return names[i][1];
        }
    }
    return machine;
}

static void add_processor() {
    char* text;

    add("Processor", computer.processor[0] != '\0' ? computer.processor : "Unknown");
    text = add_line("Threads");
    add_number(text, TEXT_SIZE, computer.processors);
    if (computer.megahertz > 0) {
        uint32_t hundredths = (computer.megahertz + 5) / 10;

        text = add_line("Speed");
        add_number(text, TEXT_SIZE, hundredths / 100);
        add_text(text, TEXT_SIZE, hundredths % 100 < 10 ? ".0" : ".");
        add_number(text, TEXT_SIZE, hundredths % 100);
        add_text(text, TEXT_SIZE, " GHz");
    }
}

static void add_network() {
    static const char digits[] = "0123456789ABCDEF";
    char* text;

    if (computer.network_card[0] == '\0') {
        add("Card", "None");
        return;
    }
    add("Card", computer.network_card);
    add("Cable", computer.has_cable ? "Connected" : "Not connected");
    text = add_line("Address");
    for (int i = 24; i >= 0 && computer.address != 0; i -= 8) {
        add_number(text, TEXT_SIZE, computer.address >> i & 0xFF);
        add_text(text, TEXT_SIZE, i > 0 ? "." : "");
    }
    add_text(text, TEXT_SIZE, computer.address == 0 ? "None" : "");
    text = add_line("MAC address");
    for (int i = 0; i < 6; i++) {
        char part[] = { digits[computer.network_number[i] >> 4], digits[computer.network_number[i] & 15], i < 5 ? ':' : '\0', '\0' };

        add_text(text, TEXT_SIZE, part);
    }
}

static void make_lines() {
    struct SwapDetails swap;
    struct SoundDetails sound;
    char* text;

    num_lines = 0;
    add("Computer", "");
    add_processor();
    text = add_line("Memory");
    add_size(text, TEXT_SIZE, computer.memory);
    add_text(text, TEXT_SIZE, " (");
    add_size(text, TEXT_SIZE, computer.memory_free);
    add_text(text, TEXT_SIZE, " free)");
    if (swap_details(&swap, false) && swap.size != 0) {
        text = add_line("Swap file");
        add_size(text, TEXT_SIZE, swap.size);
        add_text(text, TEXT_SIZE, " (");
        add_size(text, TEXT_SIZE, swap.size - swap.used);
        add_text(text, TEXT_SIZE, " free)");
    }
    add("Firmware", computer.has_uefi ? "UEFI" : "BIOS");
    if (computer.machine[0] != '\0') {
        text = add_line("Virtual machine");
        add_text(text, TEXT_SIZE, machine_name(computer.machine));
    }
    if (computer.screen_width > 0) {
        text = add_line("Screen");
        add_number(text, TEXT_SIZE, computer.screen_width);
        add_text(text, TEXT_SIZE, " x ");
        add_number(text, TEXT_SIZE, computer.screen_height);
    }
    if (sound_details(&sound)) {
        add("Sound card", sound.has_card ? sound.card : "None");
    }

    add("Disks", "");
    for (uint32_t i = 0; i < computer.num_disks; i++) {
        static const char* const names[] = { "Disk 1", "Disk 2", "Disk 3", "Disk 4", "Disk 5", "Disk 6", "Disk 7", "Disk 8" };

        text = add_line(names[i]);
        add_size(text, TEXT_SIZE, computer.disks[i].size);
        add_text(text, TEXT_SIZE, "  ");
        add_text(text, TEXT_SIZE, computer.disks[i].name);
    }
    if (computer.num_disks == 0) {
        add("Disk", "None");
    }

    add("Network", "");
    add_network();

    add("Folf-OS", "");
    add("Version", computer.version);
    add_size(add_line("Kernel"), TEXT_SIZE, computer.kernel_size);
    text = add_line("User");
    add_text(text, TEXT_SIZE, computer.user[0] != '\0' ? computer.user : "None (portable)");
    add_text(text, TEXT_SIZE, computer.user[0] != '\0' && computer.is_admin ? " (admin)" : "");
    add_time(add_line("Uptime"), TEXT_SIZE, computer.time_on);
}

// ---- On the screen ----

static void print_lines() {
    for (int i = 0; i < num_lines; i++) {
        if (lines[i].text[0] == '\0') {
            print(i > 0 ? "\n" : "");
            set_color(LIGHT_CYAN, BLACK);
            print(lines[i].name);
            set_color(WHITE, BLACK);
        } else {
            print("  ");
            print(lines[i].name);
            for (int space = strlen(lines[i].name); space < NAME_COLUMNS; space++) {
                print(" ");
            }
            print(lines[i].text);
        }
        print("\n");
    }
}

static int rows_shown() {
    return window_rows - TOP_ROWS - 1;
}

static void draw() {
    int last = num_lines - rows_shown();
    char title[40] = "Folf-OS ";

    top = top > last ? last : top;
    top = top < 0 ? 0 : top;
    add_text(title, sizeof(title), computer.version);
    paint_forget_spots();
    paint_fill(0, 0, paint_width, paint_height, PAINT_FACE);
    paint_fill(0, 0, paint_width, 2 * CELL_HEIGHT + 8, PAINT_CHOSEN);
    paint_text(2 * CELL_WIDTH, 12, title, PAINT_LIGHT);
    for (int i = 0; i < rows_shown() && top + i < num_lines; i++) {
        const struct Line* line = &lines[top + i];
        int y = (TOP_ROWS + i) * CELL_HEIGHT;

        if (line->text[0] == '\0') {
            int end = (3 + (int) strlen(line->name)) * CELL_WIDTH;

            paint_text(2 * CELL_WIDTH, y, line->name, PAINT_CHOSEN);
            paint_fill(end, y + 8, paint_width - end - 4 * CELL_WIDTH, 1, PAINT_SHADOW);
            paint_fill(end, y + 9, paint_width - end - 4 * CELL_WIDTH, 1, PAINT_LIGHT);
        } else {
            paint_text(3 * CELL_WIDTH, y, line->name, PAINT_WEAK);
            paint_text_in((3 + NAME_COLUMNS) * CELL_WIDTH, y, paint_width - (NAME_COLUMNS + 7) * CELL_WIDTH, line->text, PAINT_TEXT);
        }
    }
    if (last > 0) { // arrows on the right
        for (int i = 0; i < 2; i++) {
            int row = i == 0 ? TOP_ROWS : window_rows - 2;

            paint_box(paint_width - 24, row * CELL_HEIGHT, 20, CELL_HEIGHT, false);
            for (int line = 0; line < 4; line++) {
                int width = i == 0 ? line : 3 - line;

                paint_fill(paint_width - 15 - width, row * CELL_HEIGHT + 6 + line, 2 + 2 * width, 1, PAINT_TEXT);
            }
            paint_spot(window_columns - 3, row, 3, 1, i == 0 ? KEY_ROW_UP : KEY_ROW_DOWN);
        }
    }
    paint_show();
}

int main() {
    int width;
    int height;

    if (!computer_details(&computer)) {
        print("This needs a newer Folf-OS.\n");
        return 1;
    }
    make_lines();
    if (!desktop_get_size(&width, &height) || !window_start() || !paint_start()) {
        print_lines();
        return 0;
    }
    while (true) {
        computer_details(&computer);
        make_lines();
        draw();

        int key = paint_read_key_within(SHOW_TIME);
        switch (key) {
            case KEY_ESCAPE: case 'q': return 0;
            case KEY_UP: case KEY_ROW_UP: top--; break;
            case KEY_DOWN: case KEY_ROW_DOWN: top++; break;
            case KEY_PAGE_UP: top -= rows_shown(); break;
            case KEY_PAGE_DOWN: top += rows_shown(); break;
            case KEY_HOME: top = 0; break;
            case KEY_END: top = num_lines; break;
            case KEY_CHANGED:
                if (!paint_start()) {
                    return 1;
                }
        }
    }
}
