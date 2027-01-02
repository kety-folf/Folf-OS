#include "../lib/dialog.h"
#include "../lib/disks.h"
#include "../lib/files.h"
#include "../lib/paint.h"
#include "../lib/words.h"

// Shows how disks are divided, makes and deletes partitions, and formats them. A part of
// Folf-OS. On the text screen it only prints what is there.

#define KEY_NEW 1000
#define KEY_FORMAT 1001
#define KEY_REMOVE 1002
#define KEY_ERASE 1003
#define KEY_CHECK 1004
#define KEY_FIRST_DISK 1010
#define KEY_FIRST_ROW 1100

#define MOST_DISKS 8
#define SHOW_TIME 1000 // ms until the disks are looked at again
#define BAR_ROW 4
#define LIST_ROW 8 // where the names of the columns are
#define TEXT_SIZE 120
#define SECTORS_PER_MB 2048
#define LEAST_BTRFS_MB 136
#define LEAST_MB 4 // for one drive
#define WIDE_COLUMNS 46 // for all buttons with their whole names
#define MOST_OLD_MB (2048 * 1024) // MBR, and also FAT32

#define FREE_UNKNOWN -1

static struct DiskDetails disks[MOST_DISKS];
static int num_disks;
static struct DiskDetails new_disks[MOST_DISKS];
static int shown; // the number of a disk
static int chosen; // the number of a part
static int top;
static int64_t free_bytes[DISK_MOST_PARTS]; // of the drives on this disk, or below 0
static bool is_counted[DISK_MOST_PARTS];
static char message[TEXT_SIZE];

static const uint32_t part_colors[] = { 0xD86A28, 0x3C8C50, 0x2C6CA8, 0x8C4CA0, 0xB08C20, 0x308C98 };
#define NUM_COLORS (sizeof(part_colors) / sizeof(part_colors[0]))

// ---- What is there ----

static const struct DiskDetails* disk_now() { // or NULL
    return shown < num_disks ? &disks[shown] : NULL;
}

static const struct DiskPart* part_now() { // or NULL
    const struct DiskDetails* disk = disk_now();

    return disk != NULL && (uint32_t) chosen < disk->num_parts ? &disk->parts[chosen] : NULL;
}

static void forget_counts() {
    memset(is_counted, 0, sizeof(is_counted));
    for (int i = 0; i < DISK_MOST_PARTS; i++) {
        free_bytes[i] = FREE_UNKNOWN;
    }
}

static void show_disk(int number) {
    shown = number;
    chosen = 0;
    top = 0;
    forget_counts();
}

// Look at all disks again. Returns false if everything is as it was.
static bool load() {
    uint32_t old_id = num_disks > 0 ? disks[shown].id : 0;
    int count = 0;

    memset(new_disks, 0, sizeof(new_disks));
    while (count < MOST_DISKS && disk_get(count, &new_disks[count])) {
        count++;
    }
    if (count == num_disks && memcmp(disks, new_disks, sizeof(disks)) == 0) {
        return false;
    }
    memcpy(disks, new_disks, sizeof(disks));
    num_disks = count;

    // stay at the same disk, if it is still there
    int number = 0;
    while (number < num_disks && disks[number].id != old_id) {
        number++;
    }
    if (number == num_disks) {
        show_disk(0);
        return true;
    }
    shown = number;
    chosen = (uint32_t) chosen < disks[shown].num_parts ? chosen : 0;
    forget_counts();
    return true;
}

static int64_t count_free(const char* drive) {
    struct DriveDetails details;

    for (int i = 0; drive_details(i, &details); i++) {
        if (strcmp(details.name, drive) == 0) {
            return drive_free(i);
        }
    }
    return FREE_UNKNOWN;
}

// Count one drive, because it can take long. False if all are done.
static bool count_next() {
    const struct DiskDetails* disk = disk_now();

    for (uint32_t i = 0; disk != NULL && i < disk->num_parts; i++) {
        if (disk->parts[i].drive[0] != '\0' && !is_counted[i]) {
            is_counted[i] = true;
            free_bytes[i] = count_free(disk->parts[i].drive);
            return true;
        }
    }
    return false;
}

static void add_sectors(char* text, size_t size, uint64_t sectors) {
    add_size(text, size, sectors * DISK_SECTOR_SIZE);
}

static const char* table_name(const struct DiskDetails* disk) {
    return disk->is_damaged ? "damaged partition table" : disk->table == DISK_GPT ? "GPT" : disk->table == DISK_MBR ? "MBR" : "no partitions";
}

// Like "VMware Virtual NVMe Disk, 8.0 GB, GPT"
static void add_disk(char* text, size_t size, const struct DiskDetails* disk) {
    add_text(text, size, disk->name);
    add_text(text, size, ", ");
    add_sectors(text, size, disk->num_sectors);
    add_text(text, size, ", ");
    add_text(text, size, table_name(disk));
}

static const char* files_name(const struct DiskPart* part) {
    return part->is_free ? "Free space" : part->files[0] != '\0' ? part->files : "Unknown";
}

// ---- What is possible ----

static bool can_add() {
    return part_now() != NULL && part_now()->is_free && disk_now()->room > 0;
}

static bool can_format() {
    const struct DiskPart* part = part_now();

    return part != NULL && !part->is_free && !part->is_system && !disk_now()->is_damaged && part->num_sectors >= LEAST_MB * SECTORS_PER_MB;
}

// Only FAT and exFAT. Btrfs and ext4 repair themselves after a power cut, and NTFS is only read.
static bool can_check() {
    const struct DiskPart* part = part_now();

    return part != NULL && part->drive[0] != '\0' && (memcmp(part->files, "FAT", 3) == 0 || strcmp(part->files, "exFAT") == 0);
}

static bool can_remove() {
    const struct DiskPart* part = part_now();

    return part != NULL && !part->is_free && !part->is_system && !disk_now()->is_damaged && disk_now()->table != DISK_NO_TABLE;
}

static bool can_erase() {
    return disk_now() != NULL && !disk_now()->is_system;
}

// ---- Drawing ----

static int rows_shown() {
    int count = window_rows - LIST_ROW - 5;

    return count > 0 ? count : 1;
}

static uint32_t part_color(const struct DiskDetails* disk, int number) {
    int color = 0;

    if (disk->parts[number].is_free) {
        return PAINT_LIGHT;
    }
    for (int i = 0; i < number; i++) {
        color += !disk->parts[i].is_free;
    }
    return part_colors[color % NUM_COLORS];
}

static void draw_disks() {
    int column = 1;

    for (int i = 0; i < num_disks; i++) {
        char text[10] = "Disk ";
        int columns;

        add_number(text, sizeof(text), i + 1);
        columns = strlen(text) + 2;
        paint_box(column * CELL_WIDTH, 6, columns * CELL_WIDTH, 24, i == shown);
        if (i == shown) {
            paint_fill(column * CELL_WIDTH + 1, 7, columns * CELL_WIDTH - 2, 22, PAINT_CHOSEN);
        }
        paint_text((column + 1) * CELL_WIDTH, 10, text, i == shown ? PAINT_LIGHT : PAINT_TEXT);
        paint_spot(column, 0, columns, 2, KEY_FIRST_DISK + i);
        column += columns + 1;
    }
}

// The whole disk, with each part as wide as it is big. Small ones are still visible.
static void draw_bar(const struct DiskDetails* disk) {
    int x = CELL_WIDTH;
    int y = BAR_ROW * CELL_HEIGHT;
    int width = paint_width - 2 * CELL_WIDTH;
    int height = 3 * CELL_HEIGHT - 8;
    int next = x + 1;

    paint_box(x, y, width, height, true);
    for (uint32_t i = 0; i < disk->num_parts; i++) {
        const struct DiskPart* part = &disk->parts[i];
        int left = x + 1 + (width - 2) * (part->start / SECTORS_PER_MB) / (disk->num_sectors / SECTORS_PER_MB + 1);
        int right = x + 1 + (width - 2) * ((part->start + part->num_sectors) / SECTORS_PER_MB) / (disk->num_sectors / SECTORS_PER_MB + 1);

        left = left < next ? next : left;
        right = right < left + 6 ? left + 6 : right;
        right = right > x + width - 1 ? x + width - 1 : right;
        next = right;
        if (left >= right) {
            return; // too many for this window; the list has them all
        }
        if ((int) i == chosen) {
            paint_fill(left, y + 1, right - left, height - 2, PAINT_TEXT);
            paint_fill(left + 2, y + 3, right - left - 4, height - 6, part_color(disk, i));
        } else {
            paint_fill(left, y + 1, right - left - 1, height - 2, part_color(disk, i));
        }
        const char* name = part->drive[0] != '\0' ? part->drive : files_name(part);
        if ((int) strlen(name) * CELL_WIDTH + 12 < right - left) {
            paint_text(left + 6, y + (height - CELL_HEIGHT) / 2, name, part->is_free ? PAINT_WEAK : PAINT_LIGHT);
        }

        int first = left / CELL_WIDTH;
        paint_spot(first, BAR_ROW, (right - 1) / CELL_WIDTH - first + 1, 3, KEY_FIRST_ROW + i);
    }
}

// Where each column starts, in cells. The last two end there instead.
static const struct { const char* name; int place; } columns[] = {
    { "Drive", 4 }, { "Files", 11 }, { "Size", 34 }, { "Free", 44 },
};

static void draw_in_column(int number, int y, const char* text, uint32_t color) {
    int place = columns[number].place;

    paint_text((number >= 2 ? place - (int) strlen(text) : place) * CELL_WIDTH, y, text, color);
}

static void draw_row(const struct DiskDetails* disk, int number, int y) {
    const struct DiskPart* part = &disk->parts[number];
    bool is_chosen = number == chosen;
    uint32_t color = is_chosen ? PAINT_LIGHT : part->is_free ? PAINT_WEAK : PAINT_TEXT;
    char text[32] = "";

    if (is_chosen) {
        paint_fill(CELL_WIDTH, y, paint_width - 2 * CELL_WIDTH, CELL_HEIGHT, PAINT_CHOSEN);
    }
    paint_fill(2 * CELL_WIDTH, y + 3, 10, 10, PAINT_TEXT);
    paint_fill(2 * CELL_WIDTH + 1, y + 4, 8, 8, part_color(disk, number));
    draw_in_column(0, y, part->drive, color);
    draw_in_column(1, y, files_name(part), color);
    add_sectors(text, sizeof(text), part->num_sectors);
    draw_in_column(2, y, text, color);
    text[0] = '\0';
    if (part->drive[0] != '\0' && free_bytes[number] >= 0) {
        add_size(text, sizeof(text), free_bytes[number]);
    }
    draw_in_column(3, y, text, color);
    if (part->is_system || disk->needs_check[number]) {
        paint_text(46 * CELL_WIDTH, y, !disk->needs_check[number] ? "Folf-OS" : part->is_system ? "Folf-OS, needs a check" : "Needs a check", color);
    }
}

static void draw_list(const struct DiskDetails* disk) {
    int y = LIST_ROW * CELL_HEIGHT;
    int last = (int) disk->num_parts - rows_shown();

    top = top > last ? last : top;
    top = top < 0 ? 0 : top;
    paint_box(CELL_WIDTH, y - 3, paint_width - 2 * CELL_WIDTH, CELL_HEIGHT + 3, false);
    for (int i = 0; i < 4; i++) {
        draw_in_column(i, y - 2, columns[i].name, PAINT_TEXT);
    }
    paint_fill(CELL_WIDTH, y + CELL_HEIGHT, paint_width - 2 * CELL_WIDTH, rows_shown() * CELL_HEIGHT, PAINT_LIGHT);
    for (int i = 0; i < rows_shown() && top + i < (int) disk->num_parts; i++) {
        draw_row(disk, top + i, y + (1 + i) * CELL_HEIGHT);
        paint_spot(1, LIST_ROW + 1 + i, window_columns - 2, 1, KEY_FIRST_ROW + top + i);
    }
}

static void draw() {
    const struct DiskDetails* disk = disk_now();
    char text[TEXT_SIZE] = "";
    int row = window_rows - 2;

    paint_forget_spots();
    paint_fill(0, 0, paint_width, paint_height, PAINT_FACE);
    if (disk == NULL) {
        paint_text(2 * CELL_WIDTH, 2 * CELL_HEIGHT, "No disks.", PAINT_TEXT);
        return;
    }
    draw_disks();
    add_disk(text, sizeof(text), disk);
    paint_text_in(CELL_WIDTH, 2 * CELL_HEIGHT + 6, paint_width - 2 * CELL_WIDTH, text, PAINT_TEXT);
    draw_bar(disk);
    draw_list(disk);

    int column = paint_button(1, row, "New", KEY_NEW, can_add()) + 1;
    column = paint_button(column, row, "Format", KEY_FORMAT, can_format()) + 1;
    column = paint_button(column, row, "Check", KEY_CHECK, can_check()) + 1;
    column = paint_button(column, row, "Delete", KEY_REMOVE, can_remove()) + 1;
    paint_button(column, row, window_columns >= WIDE_COLUMNS ? "Erase disk" : "Erase", KEY_ERASE, can_erase());
    paint_text_in(CELL_WIDTH, (window_rows - 3) * CELL_HEIGHT - 4, paint_width - 2 * CELL_WIDTH, message, PAINT_TEXT);
}

// ---- Changing ----

static void tell(const char* text) {
    message[0] = '\0';
    add_text(message, sizeof(message), text);
}

static const char* explain(int64_t problem) {
    switch (problem) {
        case -6: return "Folf-OS can only read this kind.";
        case -8: return "There is not enough room.";
        case -10: return "The disk doesn't work, or is write-protected.";
        case -11: return "Only an admin can change disks.";
        case -12: return "It is too big for FAT32.";
        case -54: return "The disk has changed. Look again.";
        case -55: return "Files on it are open. Close them first.";
        case -56: return "Not enough memory.";
        default: return "That didn't work.";
    }
}

static void apply(const char* title, const struct DiskChange* change) {
    struct Box box = dialog_draw_box(title, 6);

    paint_text((box.column + 2) * CELL_WIDTH, (box.row + 2) * CELL_HEIGHT, "Working. Don't unplug the disk.", PAINT_TEXT);
    paint_show();

    int64_t result = disk_change(change);
    load();
    forget_counts();
    for (uint32_t i = 0; disk_now() != NULL && i < disk_now()->num_parts; i++) {
        const struct DiskPart* part = &disk_now()->parts[i];

        if (change->start >= part->start && change->start < part->start + part->num_sectors) {
            chosen = i;
        }
    }
    tell(result == 0 ? "Done." : explain(result));
}

static bool is_sure(const char* title, const char* what) {
    char question[TEXT_SIZE] = "Everything on ";
    char answer[10] = "";

    add_text(question, sizeof(question), what);
    add_text(question, sizeof(question), " will be lost. Type ERASE to go on.");
    if (!dialog_ask_about(title, question, answer, sizeof(answer))) {
        return false;
    }
    if (strcmp(answer, "ERASE") != 0) {
        tell("Nothing was changed.");
        return false;
    }
    return true;
}

// Like "hd1 (FAT32, 2.0 GB)"
static void add_part_name(char* text, size_t size, const struct DiskPart* part) {
    add_text(text, size, part->drive[0] != '\0' ? part->drive : "this partition");
    add_text(text, size, " (");
    add_text(text, size, files_name(part));
    add_text(text, size, ", ");
    add_sectors(text, size, part->num_sectors);
    add_text(text, size, ")");
}

// Returns false if they don't want to.
static bool choose_files(const char* title, uint64_t num_sectors, uint32_t* files) {
    bool is_small = num_sectors <= 512 * SECTORS_PER_MB;
    const char* names[3] = { "exFAT" };
    uint32_t kinds[3] = { DISK_EXFAT };
    char text[TEXT_SIZE] = "";
    int count = 1;

    if (num_sectors >= LEAST_BTRFS_MB * SECTORS_PER_MB) {
        kinds[count] = DISK_BTRFS;
        names[count++] = "Btrfs";
    }
    if (num_sectors <= UINT32_MAX) { // FAT32 can't be bigger
        kinds[count] = DISK_FAT;
        names[count++] = is_small ? "FAT16" : "FAT32";
    }
    add_text(text, sizeof(text), is_small ? "FAT16 works everywhere. exFAT is for newer systems."
        : "FAT32 works everywhere, with files up to 4 GB. exFAT is for newer systems.");
    if (num_sectors >= LEAST_BTRFS_MB * SECTORS_PER_MB) {
        add_text(text, sizeof(text), " Btrfs is for Folf-OS and Linux.");
    }

    int choice = dialog_choose(title, text, names, count);
    *files = choice >= 0 ? kinds[choice] : DISK_FAT;
    return choice >= 0;
}

static void add_partition() {
    static const char title[] = "New partition";
    struct DiskPart part = *part_now(); // the list can change while we ask
    struct DiskChange change = { .id = disk_now()->id, .action = DISK_ADD, .start = part.start };
    uint64_t most = part.num_sectors / SECTORS_PER_MB;
    char question[TEXT_SIZE] = "Size in MB, from 4 to ";
    char answer[16] = "";
    int64_t megabytes;

    add_number(question, sizeof(question), most);
    add_text(question, sizeof(question), ":");
    add_number(answer, sizeof(answer), most);
    if (!dialog_ask_about(title, question, answer, sizeof(answer))) {
        return;
    }
    if (!read_number(answer, &megabytes) || megabytes < LEAST_MB || (uint64_t) megabytes > most) {
        tell("That size isn't possible.");
        return;
    }
    change.num_sectors = (uint64_t) megabytes == most ? part.num_sectors : (uint64_t) megabytes * SECTORS_PER_MB;
    if (choose_files(title, change.num_sectors, &change.files)) {
        apply(title, &change);
    }
}

static void format_partition() {
    static const char title[] = "Format";
    struct DiskPart part = *part_now();
    struct DiskChange change = { .id = disk_now()->id, .action = DISK_FORMAT, .start = part.start, .num_sectors = part.num_sectors };
    char what[TEXT_SIZE] = "";

    add_part_name(what, sizeof(what), &part);
    if (choose_files(title, part.num_sectors, &change.files) && is_sure(title, what)) {
        apply(title, &change);
    }
}

static void remove_partition() {
    static const char title[] = "Delete partition";
    struct DiskPart part = *part_now();
    struct DiskChange change = { .id = disk_now()->id, .action = DISK_REMOVE, .start = part.start, .num_sectors = part.num_sectors };
    char what[TEXT_SIZE] = "";

    add_part_name(what, sizeof(what), &part);
    if (is_sure(title, what)) {
        apply(title, &change);
    }
}

static void erase_disk() {
    static const char title[] = "Erase disk";
    static const char* const tables[] = { "MBR", "GPT" };
    struct DiskChange change = { .id = disk_now()->id, .action = DISK_ERASE };
    bool is_big = disk_now()->num_sectors / SECTORS_PER_MB > MOST_OLD_MB;
    char what[TEXT_SIZE] = "";

    add_text(what, sizeof(what), disk_now()->name);
    add_text(what, sizeof(what), " (");
    add_sectors(what, sizeof(what), disk_now()->num_sectors);
    add_text(what, sizeof(what), ")");

    int choice = dialog_choose(title, is_big ? "MBR works everywhere, but only with the first 2 TB. GPT can use the whole disk."
        : "MBR works everywhere. GPT is for newer computers, and for more than 4 partitions.", tables, 2);
    change.table = choice == 1 ? DISK_GPT : DISK_MBR;
    if (choice >= 0 && is_sure(title, what)) {
        apply(title, &change);
    }
}

// ---- Checking ----

static void add_count(char* text, size_t size, uint32_t count, const char* one, const char* many) {
    if (count > 0) {
        add_number(text, size, count);
        add_text(text, size, count == 1 ? one : many);
    }
}

// Like "2 mistakes. 3 damaged: notes.txt, cat.png, ... 1.2 MB lost."
static void add_report(char* text, size_t size, const struct DiskReport* report) {
    uint32_t damaged = report->shortened + report->removed + report->left;

    add_count(text, size, report->mistakes, " mistake. ", " mistakes. ");
    add_count(text, size, damaged, " damaged", " damaged");
    for (uint32_t i = 0; i < damaged && i < DISK_REPORT_NAMES && report->names[i][0] != '\0'; i++) {
        add_text(text, size, i == 0 ? ": " : ", ");
        add_text(text, size, report->names[i]);
    }
    add_text(text, size, damaged > DISK_REPORT_NAMES ? ", ... " : damaged > 0 ? ". " : "");
    if (report->lost_space > 0) {
        add_size(text, size, report->lost_space);
        add_text(text, size, " used by nothing. ");
    }
}

static bool is_good(const struct DiskReport* report) {
    return report->mistakes + report->shortened + report->removed + report->left == 0 && report->lost_space == 0;
}

static int64_t check(const char* title, const struct DiskChange* change, struct DiskReport* report) {
    struct Box box = dialog_draw_box(title, 6);

    paint_text((box.column + 2) * CELL_WIDTH, (box.row + 2) * CELL_HEIGHT, "Working. Don't unplug the disk.", PAINT_TEXT);
    paint_show();

    int64_t result = disk_check(change, report);
    load();
    return result;
}

static void check_partition() {
    struct DiskPart part = *part_now();
    struct DiskChange change = { .id = disk_now()->id, .action = DISK_CHECK, .start = part.start, .num_sectors = part.num_sectors };
    struct DiskReport report;
    char title[20] = "Check ";
    char text[400] = "";

    add_text(title, sizeof(title), part.drive);
    if (part.is_system) {
        change.action = DISK_CHECK_LATER;
        if (dialog_confirm(title, "Folf-OS runs from it, so this has to wait until the next start. Mistakes are repaired then.", "Check at start")) {
            int64_t result = disk_check(&change, &report);

            load();
            tell(result == 0 ? "It will be checked at the next start." : explain(result));
        }
        return;
    }

    int64_t result = check(title, &change, &report);
    if (result != 0) {
        tell(explain(result));
        return;
    }
    if (is_good(&report)) {
        add_number(text, sizeof(text), report.files);
        add_text(text, sizeof(text), report.files == 1 ? " file, " : " files, ");
        add_number(text, sizeof(text), report.folders);
        add_text(text, sizeof(text), report.folders == 1 ? " folder. No mistakes." : " folders. No mistakes.");
        dialog_tell(title, text);
        return;
    }
    add_report(text, sizeof(text), &report);
    if (!dialog_confirm(title, text, "Repair")) {
        return;
    }

    change.action = DISK_REPAIR;
    result = check(title, &change, &report);
    text[0] = '\0';
    add_text(text, sizeof(text), result != 0 ? explain(result) : report.left > 0 ? "Repaired, except for what can't be read." : "Repaired.");
    if (result == 0 && report.is_space_kept) {
        add_text(text, sizeof(text), " The space that nothing uses may belong to damaged files, so it wasn't freed. Another check does that.");
    }
    dialog_tell(title, text);
}

// ---- Keys and clicks ----

static void choose(int number) {
    int count = disk_now() != NULL ? disk_now()->num_parts : 0;

    number = number >= count ? count - 1 : number;
    chosen = number < 0 ? 0 : number;
    top = chosen < top ? chosen : chosen >= top + rows_shown() ? chosen - rows_shown() + 1 : top;
}

static void handle_key(int key) {
    if (key != 0 && key != KEY_CHANGED) {
        message[0] = '\0';
    }
    switch (key) {
        case KEY_ESCAPE: case 'q': exit(0);
        case KEY_CHANGED:
            if (!paint_start()) {
                exit(1);
            }
            return;
        case KEY_UP: choose(chosen - 1); return;
        case KEY_DOWN: choose(chosen + 1); return;
        case KEY_HOME: choose(0); return;
        case KEY_END: choose(DISK_MOST_PARTS); return;
        case '\t':
            if (num_disks > 0) {
                show_disk((shown + 1) % num_disks);
            }
            return;
        case KEY_NEW: case 'n':
            if (can_add()) {
                add_partition();
            } else if (part_now() != NULL && part_now()->is_free) {
                tell("The partition table is full.");
            }
            return;
        case KEY_FORMAT: case 'f':
            if (can_format()) {
                format_partition();
            }
            return;
        case KEY_CHECK: case 'c':
            if (can_check()) {
                check_partition();
            }
            return;
        case KEY_REMOVE: case KEY_DELETE: case 'd':
            if (can_remove()) {
                remove_partition();
            }
            return;
        case KEY_ERASE: case 'e':
            if (can_erase()) {
                erase_disk();
            }
            return;
    }
    if (key >= KEY_FIRST_DISK && key < KEY_FIRST_DISK + num_disks) {
        show_disk(key - KEY_FIRST_DISK);
    } else if (key >= KEY_FIRST_ROW && key < KEY_FIRST_ROW + DISK_MOST_PARTS) {
        choose(key - KEY_FIRST_ROW);
    }
}

// ---- On the text screen ----

static void print_column(const char* text, int columns) {
    print(text);
    for (int i = strlen(text); i < columns; i++) {
        print(" ");
    }
}

static void print_disks() {
    for (int i = 0; i < num_disks; i++) {
        char text[TEXT_SIZE] = "Disk ";

        add_number(text, sizeof(text), i + 1);
        add_text(text, sizeof(text), ": ");
        add_disk(text, sizeof(text), &disks[i]);
        set_color(LIGHT_CYAN, BLACK);
        print(text);
        set_color(WHITE, BLACK);
        print("\n");
        for (uint32_t j = 0; j < disks[i].num_parts; j++) {
            const struct DiskPart* part = &disks[i].parts[j];

            text[0] = '\0';
            add_sectors(text, sizeof(text), part->num_sectors);
            print("  ");
            print_column(part->drive, 6);
            print_column(files_name(part), 16);
            print_column(text, 10);
            print(part->is_system ? "Folf-OS " : "");
            print(disks[i].needs_check[j] ? "needs a check\n" : "\n");
        }
    }
    print(num_disks == 0 ? "No disks.\n" : "");
}

int main() {
    int width;
    int height;

    load();
    if (!desktop_get_size(&width, &height) || !window_start() || !paint_start()) {
        print_disks();
        return 0;
    }
    dialog_start(draw);
    while (true) {
        draw();
        paint_show();

        // the free space comes later, because counting can take long
        int key = paint_read_key_within(count_next() ? 1 : SHOW_TIME);
        if (key == 0) {
            load();
        }
        handle_key(key);
    }
}
