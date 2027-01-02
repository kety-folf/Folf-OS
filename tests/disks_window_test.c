// Tests for the window of the Disks program, with a pretend computer. Runs on the build
// machine: make test
// With the name of a folder, it also saves pictures of the window there.
#define main disks_main
#include "../programs/built_in/disks.c"
#undef main

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        fflush(stdout); \
        _Exit(1); \
    } \
} while (0)

char* strstr(const char* text, const char* find);
char* strcpy(char* to, const char* from);
char* strcat(char* to, const char* more);

// ---- A pretend computer ----

static int columns_now = 80, rows_now = 25;
static bool has_desktop = true;
static uint64_t click;
static char printed[20000];
static struct DiskDetails real[MOST_DISKS + 1];
static int num_real;
static struct DiskChange last_change;
static int num_changes;
static int64_t answer_now;
static struct DiskReport report_now;
static int num_checks, num_repairs, num_later;
static jmp_buf over;
static const int* keys_left; // ends with 0
static int random_keys;
static uint32_t* shown_pixels;
static const char* folder;

static uint8_t memory[32 << 20];
static size_t memory_used;
void* memory_grow(size_t size) {
    size = (size + 4095) / 4096 * 4096;
    if (size > sizeof(memory) - memory_used) return NULL;
    memory_used += size;
    return memory + memory_used - size;
}

static void save(const char* name) { // a simple picture file (PPM)
    char path[300];
    if (folder == NULL) return;
    snprintf(path, sizeof(path), "%s/%s.ppm", folder, name);
    FILE* file = fopen(path, "wb");
    fprintf(file, "P6 %d %d 255\n", columns_now * 8, rows_now * 16);
    for (int i = 0; i < columns_now * 8 * rows_now * 16; i++) {
        uint8_t color[3] = { shown_pixels[i] >> 16, shown_pixels[i] >> 8, shown_pixels[i] };
        fwrite(color, 1, 3, file);
    }
    fclose(file);
}

static int give_key(bool may_wait) {
    static const int some[] = { KEY_UP, KEY_DOWN, KEY_HOME, KEY_END, '\t', '\n', '\n', KEY_DELETE, 'n', 'f', 'd', 'e', 'c', 'E', 'R', 'A', 'S', '4', '\b', KEY_ESCAPE, 'z' };
    if (random_keys > 0) {
        static const char* word = "";
        if (--random_keys == 0) longjmp(over, 1);
        if (*word != '\0') return *word++;
        if (!may_wait && rand() % 10 == 0) word = "\b\b\b\b\b\b\b\bERASE\n";
        if (rand() % 30 == 0) { columns_now = 40 + rand() % 121; rows_now = 12 + rand() % 53; return KEY_CHANGED; }
        if (may_wait && rand() % 4 == 0) {
            if (rand() % 4 == 0) { num_real = rand() % (MOST_DISKS + 2); for (int i = 0; i < MOST_DISKS; i++) real[i].num_parts = rand() % 4 ? rand() % 6 : rand() % 65; }
            return 0;
        }
        if (rand() % 2) { click = rand() % columns_now | rand() % rows_now << 16; return KEY_CLICK; }
        return some[rand() % (sizeof(some) / sizeof(some[0]))];
    }
    if (*keys_left == 0) longjmp(over, 1);
    return *keys_left++;
}

int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    switch (number) {
        case 20: case 21: return columns_now | rows_now << 16;
        case 22: return give_key(false);
        case 24:
            if (c == 0) return 0;
            free(shown_pixels);
            shown_pixels = malloc(columns_now * 8 * rows_now * 16 * 4);
            memcpy(shown_pixels, (void*) a, columns_now * 8 * rows_now * 16 * 4);
            return 0;
        case 25: return click;
        case 26: return has_desktop ? 1024 | 768 << 16 : 0;
        case 52: {
            struct DriveDetails* drive = (void*) b;
            if (a > 4) return 0;
            memset(drive, 0, sizeof(*drive));
            snprintf(drive->name, sizeof(drive->name), "hd%d", (int) a);
            return 1;
        }
        case 58: return a == 1 && random_keys == 0 ? 0 : give_key(true); // it still counts
        case 59: return (a + 1) * 123456789;
        case 60:
            CHECK(c == sizeof(real[0]));
            if (a >= (uint64_t) num_real) return 0;
            memcpy((void*) b, &real[a], c);
            return 1;
        case 61:
            CHECK(b == sizeof(last_change));
            memcpy(&last_change, (void*) a, b);
            num_changes++;
            // whatever was clicked, it must never ask for the system itself
            for (int i = 0; i < num_real; i++) if (real[i].id == last_change.id) {
                CHECK(last_change.action != DISK_ERASE || !real[i].is_system);
                for (uint32_t j = 0; j < real[i].num_parts; j++) if (last_change.action != DISK_ERASE && real[i].parts[j].start == last_change.start)
                    CHECK(!real[i].parts[j].is_system && real[i].parts[j].is_free == (last_change.action == DISK_ADD));
            }
            return answer_now;
        case 63: {
            const struct DiskChange* change = (void*) a;
            bool is_known = false;
            CHECK(c == sizeof(report_now) && change->action >= DISK_CHECK && change->action <= DISK_CHECK_LATER);
            num_checks += change->action == DISK_CHECK; num_repairs += change->action == DISK_REPAIR; num_later += change->action == DISK_CHECK_LATER;
            CHECK(num_repairs <= num_checks);
            for (int i = 0; i < num_real; i++) for (uint32_t j = 0; real[i].id == change->id && j < real[i].num_parts; j++) {
                const struct DiskPart* part = &real[i].parts[j];
                if (part->start == change->start && part->num_sectors == change->num_sectors) { is_known = true; CHECK(part->drive[0] != '\0' && part->is_system == (change->action == DISK_CHECK_LATER)); }
            }
            CHECK(is_known || random_keys > 0);
            memcpy((void*) b, &report_now, c);
            return answer_now;
        }
    }
    printf("call %d\n", (int) number);
    CHECK(!"a system call");
    return 0;
}

uint64_t time_ms() { return 0; }
int file_open(const char* path) { (void) path; return -1; }
int64_t file_read(int file, void* data, size_t size) { (void) file; (void) data; (void) size; return -1; }
int file_close(int file) { (void) file; return 0; }
void sleep_ms(uint64_t time) { (void) time; }
void print(const char* text) { strcat(printed, text); }
void set_color(enum Color text, enum Color background) { (void) text; (void) background; }
bool read_number(const char* text, int64_t* number) { char* end; *number = strtoll(text, &end, 10); return *text != '\0' && *end == '\0'; }
__attribute__((noreturn)) void exit(int code) { longjmp(over, code + 1); }

// ---- Disks ----

#define MB 2048ull

static void part(int disk, uint64_t start, uint64_t size, const char* drive, const char* files) {
    struct DiskPart* part = &real[disk].parts[real[disk].num_parts++];
    *part = (struct DiskPart) { .start = start * MB, .num_sectors = size * MB, .is_free = files[0] == '\0' };
    strcpy(part->drive, drive);
    strcpy(part->files, files);
}

static void reset() {
    memset(real, 0, sizeof(real));
    num_real = 3;
    real[0] = (struct DiskDetails) { .id = 1, .table = DISK_MBR, .num_sectors = 8192 * MB, .name = "VMware Virtual NVMe Disk", .is_system = 1, .room = 2 };
    part(0, 1, 4096, "hd0", "FAT32");
    real[0].parts[0].is_system = 1;
    part(0, 4097, 1000, "hd1", "exFAT");
    part(0, 5097, 3095, "", "");
    real[1] = (struct DiskDetails) { .id = 2, .table = DISK_GPT, .num_sectors = 476940 * MB, .name = "Samsung SSD 860 EVO", .room = 124 };
    part(1, 1, 100, "hd2", "FAT32");
    part(1, 101, 16, "", "Unknown");
    part(1, 117, 300000, "hd3", "NTFS");
    part(1, 300117, 176000, "hd4", "ext4");
    part(1, 476117, 822, "", "Linux swap");
    real[2] = (struct DiskDetails) { .id = 3, .table = DISK_NO_TABLE, .num_sectors = 5000000 * MB, .name = "Flash" };
    num_changes = num_checks = num_repairs = num_later = 0;
    answer_now = 0;
    report_now = (struct DiskReport) { .files = 1234, .folders = 1 };
    num_disks = shown = chosen = top = 0;
    memset(disks, 0, sizeof(disks));
    message[0] = '\0';
    columns_now = 80; rows_now = 25;
    random_keys = 0;
}

static void run(const int* keys) {
    keys_left = keys;
    memory_used = 0;
    if (setjmp(over) == 0) disks_main();
}
#define RUN(...) do { static const int keys[] = { __VA_ARGS__, 0 }; run(keys); } while (0)
#define ERASE_WORD 'E', 'R', 'A', 'S', 'E'

static bool is_change(enum DiskAction action, uint32_t id, uint64_t start, uint64_t size) {
    bool is_same = num_changes == 1 && last_change.action == action && last_change.id == id && last_change.start == start * MB && last_change.num_sectors == size * MB;
    num_changes = 0;
    return is_same;
}

int main(int argc, char** argv) {
    folder = argc > 1 ? argv[1] : NULL;
    srand(1);

    reset();
    RUN(KEY_DOWN); save("disks");
    CHECK(free_bytes[0] == 123456789 && free_bytes[1] == 2 * 123456789 && free_bytes[2] < 0);

    // formatting takes the whole word
    RUN('f', '\n', ERASE_WORD); save("format"); CHECK(num_changes == 0);
    reset(); RUN(KEY_DOWN, 'f', '\n', ERASE_WORD, '\n'); CHECK(is_change(DISK_FORMAT, 1, 4097, 1000) && last_change.files == DISK_EXFAT && strcmp(message, "Done.") == 0);
    reset(); RUN(KEY_DOWN, 'f', KEY_FIRST_ROW, '\n', 'E', 'R', 'A', 'S', '\n'); CHECK(num_changes == 0 && strcmp(message, "Nothing was changed.") == 0);
    reset(); RUN(KEY_DOWN, 'f', '\n', 'e', 'r', 'a', 's', 'e', '\n'); CHECK(num_changes == 0);
    reset(); RUN(KEY_DOWN, 'f', '\n', '\n', '\n', '\n'); CHECK(num_changes == 0);
    reset(); RUN(KEY_DOWN, 'f', '\n', ERASE_WORD, KEY_ESCAPE); CHECK(num_changes == 0);
    reset(); RUN(KEY_DOWN, 'd', ERASE_WORD, '\n'); CHECK(is_change(DISK_REMOVE, 1, 4097, 1000));

    // nothing for the partition of Folf-OS and its disk
    reset(); RUN('f', '\n', ERASE_WORD, '\n'); CHECK(num_changes == 0);
    reset(); RUN('d', ERASE_WORD, '\n'); CHECK(num_changes == 0);

    // a new one, with all of the room or less
    reset(); RUN(KEY_END, 'n', '\n', '\n'); CHECK(is_change(DISK_ADD, 1, 5097, 3095) && last_change.files == DISK_EXFAT);
    reset(); RUN(KEY_END, 'n', '\b', '\b', '\b', '\b', '5', '0', '0'); save("new");
    reset(); RUN(KEY_END, 'n', '\n'); save("kinds");
    reset(); RUN(KEY_END, 'n', '\n', KEY_RIGHT, '\n'); CHECK(is_change(DISK_ADD, 1, 5097, 3095) && last_change.files == DISK_BTRFS);
    reset(); RUN(KEY_END, 'n', '\n', KEY_LEFT, '\n'); CHECK(is_change(DISK_ADD, 1, 5097, 3095) && last_change.files == DISK_FAT);
    reset(); RUN(KEY_END, 'n', '\b', '\b', '\b', '\b', '1', '3', '5', '\n', KEY_RIGHT, '\n'); CHECK(is_change(DISK_ADD, 1, 5097, 135) && last_change.files == DISK_FAT);
    reset(); RUN(KEY_END, 'n', '\b', '\b', '\b', '\b', '5', '0', '0', '\n', '\n'); CHECK(is_change(DISK_ADD, 1, 5097, 500));
    reset(); RUN(KEY_END, 'n', '\b', '\b', '\b', '\b', '3', '\n', '\n'); CHECK(num_changes == 0);
    reset(); RUN(KEY_END, 'n', '0', '\n'); CHECK(num_changes == 0 && strcmp(message, "That size isn't possible.") == 0);
    reset(); RUN(KEY_END, 'n', '\b', 'x', '\n', '\n'); CHECK(num_changes == 0);
    reset(); real[0].room = 0; RUN(KEY_END, 'n'); CHECK(num_changes == 0 && strcmp(message, "The partition table is full.") == 0);

    reset(); RUN('\t', KEY_DOWN, KEY_DOWN); save("many"); CHECK(free_bytes[2] == 4 * 123456789ll);
    reset(); RUN('\t', 'e'); save("table");
    reset(); RUN('\t', 'e', '\n', ERASE_WORD, '\n'); CHECK(is_change(DISK_ERASE, 2, 0, 0) && last_change.table == DISK_MBR);
    reset(); RUN('\t', 'e', KEY_RIGHT, '\n', ERASE_WORD, '\n'); CHECK(is_change(DISK_ERASE, 2, 0, 0) && last_change.table == DISK_GPT);
    reset(); RUN('\t', 'e', KEY_LEFT, '\t', KEY_RIGHT, '\n', ERASE_WORD, '\n'); CHECK(is_change(DISK_ERASE, 2, 0, 0) && last_change.table == DISK_GPT);
    reset(); RUN(KEY_DOWN, 'f', KEY_RIGHT, KEY_RIGHT, '\n', ERASE_WORD, '\n'); CHECK(is_change(DISK_FORMAT, 1, 4097, 1000) && last_change.files == DISK_FAT);
    reset(); RUN('\t', '\t', 'e'); save("huge");
    reset(); answer_now = -55; RUN('\t', 'f', '\n', ERASE_WORD, '\n'); save("refused"); CHECK(strcmp(message, "Files on it are open. Close them first.") == 0);
    reset(); num_real = 0; RUN('n', 'f', 'd', 'e', '\t', KEY_DOWN, KEY_END); CHECK(num_changes == 0); save("none");

    // checking
    reset(); real[0].needs_check[1] = 1; RUN(KEY_DOWN); save("needs_check");
    reset(); RUN(KEY_DOWN, 'c'); save("good"); CHECK(num_checks == 1 && num_repairs == 0);
    reset(); report_now = (struct DiskReport) { .mistakes = 1, .shortened = 2, .lost_space = 1300000, .names = { "holiday in the mountains.jpg", "notes.txt" } };
    RUN(KEY_DOWN, 'c'); save("found"); CHECK(num_checks == 1 && num_repairs == 0);
    num_checks = 0; RUN('c', KEY_ESCAPE); CHECK(num_checks == 1 && num_repairs == 0);
    num_checks = 0; report_now.is_space_kept = 1; RUN('c', '\n'); save("repaired"); CHECK(num_checks == 1 && num_repairs == 1);
    reset(); answer_now = -55; RUN(KEY_DOWN, 'c'); CHECK(num_checks == 1 && num_repairs == 0 && strcmp(message, "Files on it are open. Close them first.") == 0);
    reset(); RUN('c'); save("later"); CHECK(num_checks + num_later == 0);
    reset(); RUN('c', '\n'); CHECK(num_later == 1 && strcmp(message, "It will be checked at the next start.") == 0);
    reset(); RUN(KEY_END, 'c', '\t', KEY_DOWN, 'c', KEY_DOWN, 'c', KEY_DOWN, 'c', KEY_DOWN, 'c'); CHECK(num_checks + num_later == 0); // free, or not FAT
    reset(); columns_now = 40; RUN(KEY_DOWN); save("narrow");

    // the chosen disk stays the same when another one is pulled out
    reset(); RUN('\t', KEY_DOWN);
    memmove(&real[0], &real[1], sizeof(real[0]) * 2); num_real = 2;
    load(); CHECK(shown == 0 && chosen == 1 && disks[0].id == 2);

    reset(); has_desktop = false; RUN('q'); has_desktop = true;
    CHECK(strstr(printed, "Disk 2: Samsung SSD 860 EVO, 465 GB, GPT\n") != NULL && strstr(printed, "  hd1   exFAT           1000 MB") != NULL && strstr(printed, "Folf-OS") != NULL);
    if (folder != NULL) printf("%s", printed);

    int total = 0;
    for (int i = 0; i < 30; i++) {
        reset();
        for (int j = 3; j < MOST_DISKS; j++) { real[j] = real[1]; real[j].id = j + 1; }
        for (int j = 0; j < MOST_DISKS; j++) for (uint32_t k = real[j].num_parts; k < 64; k++) { real[j].parts[k] = real[j].parts[k % 3]; real[j].parts[k].start = (476940 + k) * MB; }
        random_keys = 1000;
        answer_now = -(rand() % 70);
        run(NULL);
        total += num_changes;
    }
    CHECK(total > 0);
    printf("All tests of the Disks window passed (%d changes)\n", total);
    return 0;
}
