// Tests for accounts and permissions. Runs on the build machine: make test
#include "account_call.h"
#include "accounts.h"
#include "drives.h"
#include "location.h"
#include "open_files.h"
#include "permissions.h"
#include "random.h"
#include "sha256.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)
char* strstr(const char* text, const char* find);
char* strcpy(char* to, const char* from);

// ---- A pretend disk that can lose power ----

#define NUM_SECTORS 8192
static uint8_t disk_data[NUM_SECTORS][SECTOR_SIZE];
static int writes_left = -1; // -1 for no limit

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    (void) device;
    CHECK(sector < NUM_SECTORS);
    memcpy(data, disk_data[sector], SECTOR_SIZE);
    return true;
}

static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    CHECK(sector < NUM_SECTORS);
    if (writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    memcpy(disk_data[sector], data, SECTOR_SIZE);
    return true;
}

static bool disk_flush(struct BlockDevice* device) {
    (void) device;
    return writes_left != 0;
}

static struct BlockDevice disk = { .num_sectors = NUM_SECTORS, .read = disk_read, .write = disk_write, .flush = disk_flush };
static struct Drive drive = { .name = "hd0" };
static struct Drive other = { .name = "hd1" };

static struct Location current;
struct Location* location_current() {
    return &current;
}

struct Drive* drives_find(const char* name) {
    return same_name(name, "hd0") ? &drive : same_name(name, "hd1") ? &other : NULL;
}

void random_bytes(uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i++) data[i] = rand();
}

static struct Task task;
static bool is_foreground = true;
static uint64_t now = 0;
static int64_t other_program = 0; // what a second program got while the first one waited
static struct AccountChange other_change;
struct Task* tasks_current() { return &task; }
bool tasks_is_foreground() { return is_foreground; }
uint64_t timer_ms() { return now; }
void timer_rest() {
    now += 10;
    if (other_program == 0) other_program = account_call_change(ACCOUNT_PASSWORD, (uint64_t) &other_change);
}
bool user_memory_check(uint64_t address, uint64_t size, bool can_write) {
    (void) size;
    (void) can_write;
    return address > 4096;
}

static void mount() {
    CHECK(fat_mount(&drive.volume, &disk, 0, NUM_SECTORS));
}

static void start() {
    writes_left = -1;
    memset(disk_data, 0, sizeof(disk_data)); // no old copies
    CHECK(fat_format(&disk, 0, NUM_SECTORS));
    mount();
    CHECK(fat_make_folder(&drive.volume, "/boot") == FAT_OK);
    CHECK(accounts_create(&drive.volume, "Kety", "admin pass") == NULL);
}

// ---- Tests ----

static void check_hex(const uint8_t* hash, const char* expected) {
    char text[65];
    for (int i = 0; i < 32; i++) sprintf(text + 2 * i, "%02x", hash[i]);
    if (strcmp(text, expected) != 0) {
        printf("FAILED: hash is %s, not %s\n", text, expected);
        exit(1);
    }
}

// The right answers come from Python's hashlib.
static void test_hashes() {
    static const struct { size_t size; const char* hash; } tests[] = {
        { 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
        { 3, "9834876dcfb05cb167a5c24953eba58c4ac89b1adf57f28f2f9d09af107ee8f0" },
        { 55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318" },
        { 56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a" },
        { 63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34" },
        { 64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb" },
        { 65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0" },
        { 119, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb" },
        { 120, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c" },
        { 1000, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3" },
    };
    uint8_t data[1000];
    uint8_t hash[32];
    uint8_t salt[16];
    char longest[64] = { 0 };

    memset(data, 'a', sizeof(data));
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        sha256(data, tests[i].size, hash);
        check_hex(hash, tests[i].hash);
    }
    for (int i = 0; i < 16; i++) salt[i] = i;
    password_hash("secret", salt, 3, hash);
    check_hex(hash, "d0e89b80c47fe1b78110cc73f7877a34e3d8a7878f283d20a66a572ad6e38931");
    memset(longest, 'x', 63);
    password_hash(longest, salt, 1000, hash);
    check_hex(hash, "ca6ba2b0ae1c0bcce3a05a2e45b26db41ff47750a7b9a06a7671650e9bb37fed");
}

static void test_accounts() {
    start();
    CHECK(accounts_count() == 1 && accounts_get(0)->is_admin && strcmp(accounts_get(0)->name, "kety") == 0);
    CHECK(accounts_add("bob", "bob pass", false) == NULL);
    CHECK(accounts_add("BOB", "again", false) != NULL);
    CHECK(accounts_add("", "pass", false) != NULL && accounts_add("ninechars", "pass", false) != NULL);
    CHECK(accounts_add("a/b", "pass", false) != NULL && accounts_add("..", "pass", false) != NULL);
    CHECK(accounts_add("amy", "abc", false) != NULL && accounts_find("amy") == NULL);

    mount(); // as after a restart
    CHECK(accounts_load(&drive.volume) == NULL && accounts_count() == 2);
    CHECK(accounts_login("bob", "bob pass") != NULL && accounts_login("Bob", "bob pass") != NULL);
    CHECK(accounts_login("bob", "bob Pass") == NULL && accounts_login("bob", "") == NULL);
    CHECK(accounts_login("nobody", "") == NULL && accounts_login("", "") == NULL);
    CHECK(accounts_login("kety", "bob pass") == NULL);

    // equal passwords must not look equal, and none may be in the file
    CHECK(accounts_add("eve", "bob pass", false) == NULL);
    CHECK(memcmp(accounts_find("eve")->hash, accounts_find("bob")->hash, 32) != 0);
    for (int i = 0; i < NUM_SECTORS; i++) {
        for (int j = 0; j < SECTOR_SIZE - 8; j++) CHECK(memcmp(&disk_data[i][j], "bob pass", 8) != 0);
    }

    CHECK(accounts_set_password("bob", "new pass") == NULL);
    CHECK(accounts_login("bob", "bob pass") == NULL && accounts_login("bob", "new pass") != NULL);
    CHECK(accounts_remove("kety") != NULL); // the only admin
    CHECK(accounts_remove("nobody") != NULL);
    CHECK(accounts_remove("bob") == NULL && accounts_find("bob") == NULL && accounts_find("eve") != NULL);
    mount();
    CHECK(accounts_load(&drive.volume) == NULL && accounts_count() == 2 && accounts_login("bob", "new pass") == NULL);
}

// Lose power after every possible write. The accounts must always load, as
// they were before or after the change.
static uint32_t number_of(const char* name) { return accounts_find(name) == NULL ? 0 : accounts_find(name)->number; }

// Files on other drives belong to a number, so nobody may ever get one that was used before.
static void test_numbers() {
    start();
    CHECK(number_of("kety") == FIRST_ACCOUNT_NUMBER);
    CHECK(accounts_add("bob", "bob pass", false) == NULL && accounts_add("cat", "cat pass", false) == NULL);
    CHECK(number_of("bob") == FIRST_ACCOUNT_NUMBER + 1 && number_of("cat") == FIRST_ACCOUNT_NUMBER + 2);
    CHECK(strcmp(accounts_find_number(FIRST_ACCOUNT_NUMBER + 1)->name, "bob") == 0);
    CHECK(accounts_remove("cat") == NULL && accounts_find_number(FIRST_ACCOUNT_NUMBER + 2) == NULL && accounts_find_number(0) == NULL);
    mount();
    CHECK(accounts_load(&drive.volume) == NULL && number_of("bob") == FIRST_ACCOUNT_NUMBER + 1);
    CHECK(accounts_add("dog", "dog pass", false) == NULL && number_of("dog") == FIRST_ACCOUNT_NUMBER + 3);
    for (int i = 0; i < 20; i++) {
        uint32_t last = number_of("dog");
        CHECK(accounts_remove("dog") == NULL && accounts_add("dog", "dog pass", false) == NULL && number_of("dog") == last + 1);
    }
}

static void test_power_loss() {
    static uint8_t before[NUM_SECTORS][SECTOR_SIZE];
    int old = 0, new = 0;

    start();
    memcpy(before, disk_data, sizeof(before));
    for (int writes = 0; ; writes++) {
        memcpy(disk_data, before, sizeof(before));
        mount();
        CHECK(accounts_load(&drive.volume) == NULL);
        writes_left = writes;
        const char* problem = accounts_add("bob", "bob pass", false);
        bool has_finished = writes_left > 0;
        writes_left = -1;

        mount();
        if (accounts_load(&drive.volume) != NULL) {
            printf("FAILED: accounts lost after %d writes\n", writes);
            exit(1);
        }
        CHECK(accounts_find("kety") != NULL && accounts_count() <= 2);
        accounts_count() == 1 ? old++ : new++;
        CHECK(problem != NULL || accounts_count() == 2);

        // and they can still be changed
        CHECK(accounts_add("amy", "amy pass", false) == NULL);
        mount();
        CHECK(accounts_load(&drive.volume) == NULL && accounts_find("amy") != NULL);
        if (has_finished) break;
    }
    CHECK(old > 3 && new > 1);
}

static void test_damage() {
    struct FatEntry entry;
    start();
    CHECK(fat_find(&drive.volume, "/boot/accounts.b", &entry) == FAT_OK || fat_find(&drive.volume, "/boot/accounts.a", &entry) == FAT_OK);
    for (int i = 0; i < NUM_SECTORS; i++) {
        if (memcmp(disk_data[i], "FOLFUSER", 8) == 0) {
            for (int j = 0; j < SECTOR_SIZE; j += 7) {
                disk_data[i][j] ^= 1;
                CHECK(accounts_load(&drive.volume) != NULL && accounts_login("kety", "admin pass") == NULL);
                disk_data[i][j] ^= 1;
            }
        }
    }
    CHECK(accounts_load(&drive.volume) == NULL);
    CHECK(fat_remove(&drive.volume, &entry) == FAT_OK);
    CHECK(accounts_load(&drive.volume) != NULL && accounts_count() == 0);
}

static void check_access(const char* path, bool can_read, bool can_write) {
    struct Location location;
    CHECK(location_find(path, &location) == NULL);
    bool read = permissions_check(&location, ACCESS_READ) == FAT_OK;
    bool write = permissions_check(&location, ACCESS_WRITE) == FAT_OK;
    if (read != can_read || write != can_write) {
        printf("FAILED: %s (user \"%s\"): read %d, write %d\n", path, permissions_user(), read, write);
        exit(1);
    }
}

static void test_permissions() {
    start();
    CHECK(accounts_add("bob", "bob pass", false) == NULL);
    current.drive = &drive;
    memcpy(current.path, "/home/bob", 10);

    permissions_set_user(&drive, "bob", false);
    check_access("/", true, false);
    check_access("/new.txt", true, false);
    check_access("/programs/hello", true, false);
    check_access("/home", true, false);
    check_access("/home/new", false, false);
    check_access("/home/bob", true, false);
    check_access("/HOME/Bob/x", true, true);
    check_access("notes.txt", true, true);
    check_access("a/b/c", true, true);
    check_access("../kety", false, false);
    check_access("../kety/secret.txt", false, false);
    check_access("../../boot/kernel.bin", false, false);
    check_access("/home/bob/../kety/x", false, false);
    check_access("/home/bobby/x", false, false);
    check_access("/home/bo", false, false);
    check_access("/boot", false, false);
    check_access("/BOOT/kernel.bin", false, false);
    check_access("//boot//x", false, false);
    check_access("hd0:boot/x", false, false);
    check_access("hd0:/home/bob/x", true, true);
    check_access("hd1:/boot/x", true, true); // another drive
    check_access("hd1:/home/kety", true, true);

    permissions_set_user(&drive, "kety", true);
    check_access("/new.txt", true, true);
    check_access("/home/bob/x", true, true);
    check_access("/boot/kernel.bin", true, true);
    check_access("/boot/accounts.a", false, false);
    check_access("/BOOT/ACCOUNTS.B", false, false);

    permissions_set_user(NULL, "", true); // portable
    check_access("/boot/accounts.a", true, true);

    // the same, whatever case the disk says names are in
    permissions_set_user(&drive, "bob", false);
    for (int i = 0; i < NUM_SECTORS; i++) {
        for (int j = 0; j < SECTOR_SIZE; j += 32) {
            if (memcmp(&disk_data[i][j], "BOOT       ", 11) == 0 || memcmp(&disk_data[i][j], "KETY       ", 11) == 0) {
                disk_data[i][j + 12] = 0; // names are shown in capitals now
            }
        }
    }
    mount();
    check_access("/boot/x", false, false);
    check_access("/home/kety/x", false, false);
}

static struct AccountChange request;

// Ask like a program would.
static int64_t ask(uint64_t what, const char* yours, const char* name, const char* password, bool is_admin) {
    memset(&request, 0, sizeof(request));
    strcpy(request.your_password, yours);
    strcpy(request.name, name);
    strcpy(request.password, password);
    request.is_admin = is_admin;
    return account_call_change(what, (uint64_t) &request);
}

static void check_refused(uint64_t what, const char* yours, const char* name, const char* password, bool is_admin, const char* why) {
    static struct Account before[MAX_ACCOUNTS];
    int count = accounts_count();
    for (int i = 0; i < count; i++) before[i] = *accounts_get(i);
    if (ask(what, yours, name, password, is_admin) != PROBLEM_ACCOUNT || strcmp(request.problem, why) != 0) {
        printf("FAILED: \"%s\", not \"%s\"\n", request.problem, why);
        exit(1);
    }
    CHECK(accounts_count() == count);
    for (int i = 0; i < count; i++) CHECK(memcmp(&before[i], accounts_get(i), sizeof(before[i])) == 0);
}

static void test_calls() {
    struct AccountItem items[MAX_ACCOUNTS];
    const char* not_admin = "only an admin can do that";
    const char* wrong = "that is not your password";

    start();
    CHECK(accounts_add("bob", "bob pass", false) == NULL);
    permissions_set_user(&drive, "kety", true);
    CHECK(account_call_list((uint64_t) items, MAX_ACCOUNTS) == 2 && items[0].is_you && items[0].is_admin && !items[1].is_you && !items[1].is_admin);
    CHECK(strcmp(items[1].name, "bob") == 0 && account_call_list((uint64_t) items, 1) == 1);
    CHECK(account_call_list(5, 16) == PROBLEM_BAD_ADDRESS && account_call_change(ACCOUNT_ADD, 5) == PROBLEM_BAD_ADDRESS);
    CHECK(ask(4, "admin pass", "bob", "", false) == PROBLEM_BAD_CALL && ask(1ull << 32, "admin pass", "bob", "", false) == PROBLEM_BAD_CALL);

    // an admin, with the right and the wrong password
    uint64_t before = now;
    other_program = 0;
    memcpy(&other_change, &request, sizeof(request));
    check_refused(ACCOUNT_ADMIN, "bob pass", "bob", "", true, wrong);
    CHECK(now - before >= 2000);
    CHECK(other_program == PROBLEM_ACCOUNT && strcmp(other_change.problem, "another program is changing accounts") == 0);
    check_refused(ACCOUNT_ADMIN, "", "bob", "", true, wrong);
    check_refused(ACCOUNT_REMOVE, "x", "bob", "", false, wrong);
    check_refused(ACCOUNT_ADD, "x", "amy", "amy pass", true, wrong);
    check_refused(ACCOUNT_PASSWORD, "x", "kety", "new pass", false, wrong);
    CHECK(ask(ACCOUNT_ADMIN, "admin pass", "bob", "", true) == 0 && accounts_find("bob")->is_admin);
    check_refused(ACCOUNT_ADMIN, "admin pass", "kety", "", false, "you can't change that for yourself");
    check_refused(ACCOUNT_REMOVE, "admin pass", "KETY", "", false, "you can't delete your own account");
    CHECK(ask(ACCOUNT_ADMIN, "admin pass", "bob", "", false) == 0 && !accounts_find("bob")->is_admin);
    CHECK(accounts_set_admin("kety", false) != NULL && accounts_set_admin("nobody", true) != NULL);
    CHECK(ask(ACCOUNT_PASSWORD, "admin pass", "bob", "bob new", false) == 0 && accounts_login("bob", "bob new") != NULL);
    check_refused(ACCOUNT_PASSWORD, "admin pass", "bob", "abc", false, "passwords need 4 to 63 letters");
    check_refused(ACCOUNT_ADD, "admin pass", "../x", "long pass", false, "names can only have letters and numbers");
    check_refused(ACCOUNT_ADD, "admin pass", "ninechars", "long pass", false, "names need 1 to 8 letters");
    check_refused(ACCOUNT_ADD, "admin pass", "BOB", "long pass", false, "that account already exists");
    check_refused(ACCOUNT_REMOVE, "admin pass", "nobody", "", false, "there is no such account");
    CHECK(ask(ACCOUNT_ADD, "admin pass", "Amy", "amy pass", false) == 0 && !accounts_find("amy")->is_admin);

    // the folder of an old account must not silently go to someone else
    CHECK(ask(ACCOUNT_REMOVE, "admin pass", "bob", "", false) == 0 && accounts_find("bob") == NULL);
    CHECK(ask(ACCOUNT_ADD, "admin pass", "bob", "bob pass", false) == 1 && accounts_find("bob") == NULL);
    request.keep_files = true;
    CHECK(account_call_change(ACCOUNT_ADD, (uint64_t) &request) == 0 && accounts_find("bob") != NULL);

    // text without an end
    memset(&request, 'a', sizeof(request));
    CHECK(account_call_change(ACCOUNT_ADD, (uint64_t) &request) == PROBLEM_ACCOUNT);

    // in the background
    is_foreground = false;
    CHECK(ask(ACCOUNT_REMOVE, "admin pass", "bob", "", false) == PROBLEM_BAD_CALL && accounts_find("bob") != NULL);
    is_foreground = true;

    // a normal user can only change their own password
    permissions_set_user(&drive, "bob", false);
    check_refused(ACCOUNT_ADMIN, "bob pass", "bob", "", true, not_admin);
    check_refused(ACCOUNT_ADD, "bob pass", "eve", "eve pass", true, not_admin);
    check_refused(ACCOUNT_REMOVE, "bob pass", "amy", "", false, not_admin);
    check_refused(ACCOUNT_PASSWORD, "bob pass", "kety", "hacked", false, not_admin);
    check_refused(ACCOUNT_PASSWORD, "admin pass", "bob", "hacked", false, wrong);
    CHECK(ask(ACCOUNT_PASSWORD, "bob pass", "bob", "newest", false) == 0 && accounts_login("bob", "newest") != NULL);

    mount(); // as after a restart
    CHECK(accounts_load(&drive.volume) == NULL && accounts_count() == 3 && accounts_login("bob", "newest") != NULL && !accounts_find("bob")->is_admin);

    permissions_set_user(NULL, "", true); // portable
    CHECK(account_call_list((uint64_t) items, MAX_ACCOUNTS) == 0);
    check_refused(ACCOUNT_ADD, "", "eve", "eve pass", true, "portable mode has no accounts");
}

int main() {
    test_hashes();
    test_accounts();
    test_numbers();
    test_power_loss();
    test_damage();
    test_permissions();
    test_calls();
    printf("accounts: all tests passed\n");
    return 0;
}
