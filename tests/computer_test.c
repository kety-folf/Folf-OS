// Tests for PC info, the task manager and the texts of words.h, with a pretend computer.
// Runs on the build machine: make test
// With the name of a folder, it also saves pictures of the windows there.
#define main pcinfo_main
#define draw pcinfo_draw
#define rows_shown pcinfo_rows_shown
#define top pcinfo_top
#define computer pcinfo_computer
#include "../programs/built_in/pcinfo.c"
#undef main
#undef draw
#undef rows_shown
#undef top
#undef computer
#undef TEXT_SIZE
#undef SHOW_TIME
#define main taskmanager_main
#include "../programs/built_in/taskmanager.c"
#undef main

#include "../programs/lib/services.h"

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
static uint64_t now = 5000;
static uint64_t click;
static char printed[8000];
static struct ComputerDetails real;
static struct RunningProgram running[COMPUTER_MOST_PROGRAMS];
static int num_running;
static uint32_t ended[10];
static bool was_forced[10];
static int num_ended;
static jmp_buf over;
static void (*next_step)();
static int next_key_to_give;
static const char* picture_folder;

static struct ServiceInfo real_services[SERVICES_MOST];
static int num_services;
static int last_action;
static char last_name[24], last_line[256], opened[200];

static uint8_t memory[32 << 20];
static size_t memory_used;
void* memory_grow(size_t size) {
    size = (size + 4095) / 4096 * 4096;
    if (size > sizeof(memory) - memory_used) return NULL;
    memory_used += size;
    return memory + memory_used - size;
}

static uint32_t* shown;

// A simple picture file (PPM)
static void save(const char* name) {
    char path[300];
    if (picture_folder == NULL) return;
    snprintf(path, sizeof(path), "%s/%s.ppm", picture_folder, name);
    FILE* file = fopen(path, "wb");
    fprintf(file, "P6 %d %d 255\n", columns_now * 8, rows_now * 16);
    for (int i = 0; i < columns_now * 8 * rows_now * 16; i++) {
        uint8_t color[3] = { shown[i] >> 16, shown[i] >> 8, shown[i] };
        fwrite(color, 1, 3, file);
    }
    fclose(file);
}

int64_t system_call(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    switch (number) {
        case 20: case 21: return columns_now | rows_now << 16;
        case 24:
            if (c == 0) return 0;
            free(shown);
            shown = malloc(columns_now * 8 * rows_now * 16 * 4);
            memcpy(shown, (void*) a, columns_now * 8 * rows_now * 16 * 4);
            return 0;
        case 25: return click;
        case 26: return has_desktop ? 1024 | 768 << 16 : 0;
        case 55: CHECK(b == sizeof(real)); memcpy((void*) a, &real, b); return 0;
        case 56: CHECK(b == COMPUTER_MOST_PROGRAMS && c == sizeof(running[0])); memcpy((void*) a, running, num_running * c); return num_running;
        case 57:
            for (int i = 0; i < num_running; i++) {
                if (running[i].id == a && !running[i].is_system) { CHECK(num_ended < 10); was_forced[num_ended] = b; ended[num_ended++] = a; return 0; }
            }
            return -60;
        case 22: case 58: // 22 is for a box
            CHECK(number == 22 || (a > 0 && a <= 1000));
            next_key_to_give = 0;
            next_step();
            return next_key_to_give;
    }
    if (number == 53) { CHECK(strcmp((char*) a, "edit") == 0); strcpy(opened, (char*) b); return 0; }
    if (number == 64 || number == 65) return 0; // the clipboard
    if (number == 85 || number == 87) return -60; // the swap file
    if (number == 72) {
        CHECK(c == sizeof(struct ServiceInfo));
        if (a >= (uint64_t) num_services) return 0;
        memcpy((void*) b, &real_services[a], c);
        return 1;
    }
    if (number == 73) {
        struct { uint32_t action; char name[24]; char line[256]; char problem[64]; }* request = (void*) a;
        CHECK(b == sizeof(*request));
        last_action = request->action;
        strcpy(last_name, request->name);
        strcpy(last_line, request->line);
        if (last_action == SERVICE_START) { strcpy(request->problem, "it has no luck"); return 1; }
        return 0;
    }
    printf("call %d\n", (int) number);
    CHECK(!"a system call");
    return 0;
}

uint64_t time_ms() { return now; }
int file_open(const char* path) { (void) path; return -1; }
int64_t file_read(int file, void* data, size_t size) { (void) file; (void) data; (void) size; return -1; }
int file_close(int file) { (void) file; return 0; }
void sleep_ms(uint64_t time) { now += time; real.cycles += time * 1000; }
void print(const char* text) { strcat(printed, text); }
void set_color(enum Color text, enum Color background) { (void) text; (void) background; }
__attribute__((noreturn)) void exit(int code) { longjmp(over, code + 1); }

static void reset() {
    memset(&real, 0, sizeof(real));
    strcpy(real.version, "2.0");
    real.version_number = 11;
    strcpy(real.processor, "AMD Ryzen 5 5600X 6-Core Processor");
    strcpy(real.machine, "VMwareVMware");
    real.processors = 4;
    real.megahertz = 3696;
    real.memory = 4ull << 30;
    real.memory_free = 3ull << 30;
    real.kernel_size = 1500000;
    real.screen_width = 1024;
    real.screen_height = 768;
    strcpy(real.network_card, "Intel 82545EM");
    memcpy(real.network_number, (uint8_t[]) { 0, 0x0C, 0x29, 0xAB, 0xCD, 0xEF }, 6);
    real.has_cable = 1;
    real.address = 0xC0A80102;
    real.num_disks = 2;
    strcpy(real.disks[0].name, "VMware Virtual NVMe Disk");
    real.disks[0].size = 8ull << 30;
    strcpy(real.disks[1].name, "VMware Virtual SATA Hard Drive");
    real.disks[1].size = 1500ull << 30;
    strcpy(real.user, "kety");
    real.is_admin = 1;
    real.time_on = 93784000;
    real.cycles = 1000000;
}

// ---- Texts ----

static void test_words() {
    static const struct { uint64_t number; const char* size; } sizes[] = {
        { 0, "0 bytes" }, { 1, "1 byte" }, { 1023, "1023 bytes" }, { 1024, "1.0 KB" }, { 1434, "1.4 KB" }, { 10239, "9.9 KB" },
        { 10240, "10 KB" }, { 1048575, "1023 KB" }, { 1048576, "1.0 MB" }, { 23ull << 20, "23 MB" }, { 3ull << 29, "1.5 GB" }, { 5ull << 40, "5.0 TB" },
        { 1ull << 50, "1024 TB" }, { UINT64_MAX, "16777215 TB" },
    };
    static const struct { uint64_t ms; const char* time; } times[] = {
        { 0, "0:00" }, { 7999, "0:07" }, { 61000, "1:01" }, { 3600000, "1:00:00" }, { 12070000, "3:21:10" }, { 86400000, "1 day 0:00:00" }, { 184870000, "2 days 3:21:10" },
    };
    static const struct { uint64_t number; const char* text; } numbers[] = {
        { 0, "0" }, { 999, "999" }, { 1000, "1,000" }, { 1234567, "1,234,567" }, { UINT64_MAX, "18,446,744,073,709,551,615" },
    };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        char text[40] = "";
        add_size(text, sizeof(text), sizes[i].number);
        if (strcmp(text, sizes[i].size) != 0) printf("%s is not %s\n", text, sizes[i].size);
        CHECK(strcmp(text, sizes[i].size) == 0);
    }
    for (size_t i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
        char text[40] = "";
        add_time(text, sizeof(text), times[i].ms);
        CHECK(strcmp(text, times[i].time) == 0);
    }
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        char text[40] = "";
        add_long_number(text, sizeof(text), numbers[i].number);
        CHECK(strcmp(text, numbers[i].text) == 0);
    }
    char small[6] = "ab";
    add_text(small, sizeof(small), "cdefgh");
    CHECK(strcmp(small, "abcde") == 0);
    add_number(small, sizeof(small), 5);
    CHECK(strcmp(small, "abcde") == 0);
}

// ---- PC info ----

static int step;
static const int some_keys[] = { KEY_UP, KEY_DOWN, KEY_PAGE_UP, KEY_PAGE_DOWN, KEY_HOME, KEY_END, '\t', KEY_DELETE, 'a', 0 };

static void give_any_key() {
    if (rand() % 20 == 0) {
        columns_now = 40 + rand() % 121;
        rows_now = 12 + rand() % 53;
        next_key_to_give = KEY_CHANGED;
    } else if (rand() % 2) {
        next_key_to_give = some_keys[rand() % (sizeof(some_keys) / sizeof(some_keys[0]))];
    } else {
        click = rand() % columns_now | rand() % rows_now << 16;
        next_key_to_give = KEY_CLICK;
    }
}

static void pcinfo_step() {
    if (step == 0) save("pcinfo");
    if (step++ == 2000) { next_key_to_give = KEY_ESCAPE; return; }
    give_any_key();
}

static void test_pcinfo() {
    reset();
    has_desktop = false;
    real.screen_width = 0;
    CHECK(pcinfo_main() == 0);
    static const char* const wanted[] = { "AMD Ryzen 5 5600X", "4\n", " 3.70 GHz", "4.0 GB (3.0 GB free)", "BIOS", "VMware\n",
        "8.0 GB  VMware Virtual NVMe", "1.4 TB  VMware Virtual SATA", "192.168.1.2\n", "00:0C:29:AB:CD:EF\n", "2.0\n", "kety (admin)", "1 day 2:03:04" };
    for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) {
        if (strstr(printed, wanted[i]) == NULL) printf("no %s in:\n%s", wanted[i], printed);
        CHECK(strstr(printed, wanted[i]) != NULL);
    }
    CHECK(strstr(printed, "Screen") == NULL);

    // a computer that says nothing, and one where everything is as long as possible
    memset(&real, 0, sizeof(real));
    printed[0] = '\0';
    CHECK(pcinfo_main() == 0 && strstr(printed, "None\n") && strstr(printed, "portable"));
    reset();
    printed[0] = '\0';
    memset(real.processor, 'x', sizeof(real.processor) - 1);
    memset(real.network_card, 'x', sizeof(real.network_card) - 1);
    real.num_disks = COMPUTER_MOST_DISKS;
    for (int i = 0; i < COMPUTER_MOST_DISKS; i++) { memset(real.disks[i].name, 'x', 47); real.disks[i].size = UINT64_MAX; }
    CHECK(pcinfo_main() == 0 && strstr(printed, "Uptime"));

    has_desktop = true;
    reset();
    next_step = pcinfo_step;
    CHECK(pcinfo_main() == 0);
    columns_now = 80; rows_now = 25;
}

// ---- The task manager ----

static void add_program(uint32_t id, const char* name, uint64_t megabytes) {
    struct RunningProgram* program = &running[num_running++];
    memset(program, 0, sizeof(*program));
    program->id = id;
    program->threads = 1;
    program->memory = megabytes << 20;
    program->time = 65000;
    strcpy(program->name, name);
}

static void press(int key) { next_key_to_give = key; }
static void click_at(int column, int row) { click = column | row << 16; next_key_to_give = KEY_CLICK; }

// A second later, each processor did 1000000 cycles. Busy has worked for two of the four.
static void wait_a_second() {
    now += 1000;
    real.cycles += 1000000;
    real.time_on += 1000;
    for (int i = 0; i < 4; i++) real.rest[i] += i < 2 ? 0 : 950000;
    for (int i = 0; i < num_running; i++) {
        running[i].work += strcmp(running[i].name, "busy") == 0 ? 2000000 : running[i].is_system ? 20000 : 0;
    }
}

static void manager_step() {
    switch (step++) {
        case 0: wait_a_second(); return;
        case 1:
            CHECK(num_rows == 5 && strcmp(rows[0].name, "Folf-OS") == 0 && rows[0].threads == 2);
            CHECK(strcmp(rows[1].name, "busy") == 0 && rows[1].share == 500 && rows[2].share == 0 && rows[0].share == 10);
            CHECK(total_share == 1000 - 475);
            CHECK(rows[0].memory == (1024ull - 100 - 20 - 3 - 5) << 20);
            CHECK(!can_end());
            save("taskmanager");
            click_at(5, window_rows - 1); // the button is off
            return;
        case 2: CHECK(num_ended == 0); click_at(5, LIST_ROW + 1); return; // Folf-OS can't be chosen
        case 3: CHECK(!can_end()); press(KEY_DELETE); return;
        case 4: CHECK(num_ended == 0); click_at(5, LIST_ROW + 2); return;
        case 5: CHECK(chosen_id == 12 && can_end()); click_at(5, window_rows - 1); return;
        case 6:
            CHECK(num_ended == 1 && ended[0] == 12 && !was_forced[0] && strstr(message, "busy was asked"));
            click_at(5, window_rows - 1); // it ignored that
            return;
        case 7:
            CHECK(num_ended == 2 && ended[1] == 12 && was_forced[1]);
            running[2] = running[--num_running];
            add_program(99, "busy", 1); // another one with the same name must not be taken for it
            wait_a_second();
            return;
        case 8: CHECK(chosen_id == 0 && ending_id == 0 && strcmp(message, "It has ended.") == 0 && !can_end()); click_at(column_start(2) + 1, LIST_ROW); return;
        case 9:
            CHECK(order == ORDER_MEMORY && rows[0].id == 0);
            for (int i = 2; i < num_rows; i++) CHECK(rows[i - 1].memory >= rows[i].memory);
            press(KEY_END);
            return;
        case 10: CHECK(chosen_id == rows[num_rows - 1].id); chosen_id = 14; press(KEY_DELETE); return; // the task manager itself
        case 11: CHECK(num_ended == 2); chosen_id = 777; press(KEY_DELETE); return; // not there
        case 12:
            CHECK(num_ended == 2);
            chosen_id = 0;
            num_running = 0;
            for (int i = 0; i < COMPUTER_MOST_PROGRAMS; i++) { add_program(200 + i, "program with long name", i); running[i].is_linux = i % 2; running[i].is_system = i < 3; }
            wait_a_second();
            return;
        case 13: CHECK(num_rows == COMPUTER_MOST_PROGRAMS - 2); press(KEY_END); return;
        case 14: CHECK(chosen_id == rows[num_rows - 1].id && top + rows_shown() == num_rows); save("many"); press(KEY_HOME); return;
        case 15: CHECK(chosen_id == rows[1].id && top == 0); return;
    }
    num_ended = 0;
    if (step >= 3000) { press(KEY_ESCAPE); return; } // once more if there is a box
    if (rand() % 5 == 0) {
        int place = rand() % num_running;
        wait_a_second();
        running[place].id += 1000;
        if (rand() % 3 == 0 && num_running > 1) running[place] = running[--num_running];
    }
    give_any_key();
}

static void test_manager() {
    reset();
    step = 0;
    num_running = 0;
    add_program(10, "shell", 0); running[0].is_system = 1;
    add_program(11, "window", 0); running[1].is_system = 1;
    add_program(12, "busy", 100);
    add_program(13, "lua", 20); running[3].is_linux = 1;
    add_program(14, "taskmanager", 3); running[4].is_you = 1;
    add_program(15, "Files", 5);
    next_step = manager_step;
    int result = setjmp(over);
    if (result == 0) taskmanager_main();
    CHECK(result == 1 && step >= 3000);

    has_desktop = false;
    printed[0] = '\0';
    CHECK(taskmanager_main() == 1 && strstr(printed, "tasks"));
}

// ---- Services ----

static void add_service(const char* name, enum ServiceState state, bool is_on, const char* text) {
    struct ServiceInfo* service = &real_services[num_services++];
    memset(service, 0, sizeof(*service));
    strcpy(service->name, name); strcpy(service->message, text); strcpy(service->run, "/programs/x 80");
    service->state = state; service->starts_at_boot = is_on;
}

static void services_step() {
    int row = TAB_ROWS + 2, buttons = window_rows - 2;

    switch (step++) {
        case 0: click_at(13, 1); return;
        case 1: CHECK(is_services); save("services"); click_at(2, buttons); return; // none is chosen
        case 2: CHECK(last_action == 0); click_at(5, row + 1); return;
        case 3: save("services-chosen"); click_at(2, buttons); return;
        case 4: CHECK(last_action == SERVICE_STOP && strcmp(last_name, "db") == 0); press(KEY_UP); return;
        case 5: click_at(2, buttons); return;
        case 6: CHECK(last_action == SERVICE_START && strcmp(last_name, "bad") == 0); save("services-problem"); click_at(11, buttons); return;
        case 7: CHECK(last_action == SERVICE_TURN_ON); click_at(22, buttons); return;
        case 8: CHECK(strcmp(opened, "/boot/services/bad.log") == 0); press(KEY_DELETE); last_action = 0; return;
        case 9: CHECK(last_action == 0); press(KEY_ESCAPE); return; // it asks first
        case 10: CHECK(last_action == 0 && is_services); press(KEY_LEFT); return;
        case 11: CHECK(!is_services); press(KEY_RIGHT); return;
        case 12: real.is_admin = 0; press(KEY_LEFT); wait_a_second(); return;
        case 13: press(KEY_RIGHT); return;
        case 14: press(KEY_DOWN); return;
        case 15: click_at(2, buttons); return;
        case 16: press(KEY_DELETE); return;
        case 17: CHECK(last_action == 0); num_services = 0; wait_a_second(); return;
    }
    num_ended = 0;
    if (step >= 800) { press(KEY_ESCAPE); return; }
    if (step % 9 == 0) { num_services = rand() % SERVICES_MOST; wait_a_second(); real_services[rand() % 5].state = rand() % 9; }
    give_any_key();
    if (next_key_to_give == 'q' || next_key_to_give == KEY_ESCAPE) next_key_to_give = KEY_DOWN;
}

static void test_services() {
    has_desktop = true;
    columns_now = 80; rows_now = 25;
    reset();
    is_services = false;
    step = 0;
    add_service("bad", SERVICE_FAILED, false, "gave up, because it ended too often");
    add_service("db", SERVICE_RUNNING, true, "");
    add_service("web", SERVICE_WAITING, true, "waits for db");
    for (int i = 3; i < SERVICES_MOST; i++) { add_service("a-service-with-long-nam", i % 5, i % 2, "a message with many words in it"); real_services[i].name[0] = 'a' + i; }
    next_step = services_step;
    int result = setjmp(over);
    if (result == 0) taskmanager_main();
    CHECK(result == 1 && step >= 800);
}

int main(int argc, char** argv) {
    picture_folder = argc > 1 ? argv[1] : NULL;
    srand(1);
    test_words();
    test_pcinfo();
    test_manager();
    test_services();
    printf("All computer tests passed\n");
    return 0;
}
