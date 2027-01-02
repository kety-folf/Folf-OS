#include "accounts.h"
#include "random.h"
#include "sha256.h"
#include "string.h"

#ifndef PASSWORD_ROUNDS // the tests use fewer, to be quick
#define PASSWORD_ROUNDS 600000
#endif

// There are two places for the list. A change is written to the unused one
// before the old one is deleted, so losing power never loses the accounts. If
// both exist, the one with the highest version is right.
static const char* const paths[2] = { "/boot/accounts.a", "/boot/accounts.b" };
static const char magic[8] = "FOLFUSER";

struct AccountList {
    char magic[8];
    uint32_t version;
    uint32_t count;
    struct Account accounts[MAX_ACCOUNTS];
    uint8_t checksum[SHA256_SIZE]; // of everything above
};

static struct FatVolume* volume = NULL;
static struct AccountList list;
static int current_path = 0;

// ---- The file ----

static void make_checksum(const struct AccountList* from, uint8_t checksum[SHA256_SIZE]) {
    sha256(from, sizeof(*from) - SHA256_SIZE, checksum);
}

static bool is_valid(const struct AccountList* from) {
    uint8_t checksum[SHA256_SIZE];

    make_checksum(from, checksum);
    return memcmp(from->magic, magic, sizeof(magic)) == 0
        && from->count > 0 && from->count <= MAX_ACCOUNTS
        && memcmp(from->checksum, checksum, SHA256_SIZE) == 0;
}

// Returns FAT_DAMAGED if the file exists but isn't right.
static enum FatResult read_list(const char* path, struct AccountList* to) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;
    enum FatResult result = fat_find(volume, path, &entry);

    if (result != FAT_OK) {
        return result;
    }
    if (entry.is_folder || entry.size != sizeof(*to)) {
        return FAT_DAMAGED;
    }

    fat_open(volume, &entry, &file);
    for (uint32_t done = 0; done < sizeof(*to); done += length) {
        result = fat_read(&file, data, &length);
        if (result != FAT_OK) {
            return result;
        }
        if (length == 0 || length > sizeof(*to) - done) {
            return FAT_DAMAGED;
        }
        memcpy((uint8_t*) to + done, data, length);
    }

    return is_valid(to) ? FAT_OK : FAT_DAMAGED;
}

static enum FatResult remove_file(const char* path) {
    struct FatEntry entry;
    enum FatResult result = fat_find(volume, path, &entry);

    if (result == FAT_NOT_FOUND) {
        return FAT_OK;
    }
    return result == FAT_OK ? fat_remove(volume, &entry) : result;
}

// On Btrfs and ext4, other systems should hide them too. Here, permissions.c does that.
static enum FatResult hide(const char* path) {
    struct FatEntry entry;
    enum FatResult result = fat_find(volume, path, &entry);

    return result == FAT_OK ? fat_set_mode(volume, &entry, 0600) : result;
}

// Save a changed list. The one in memory only changes if this works.
static const char* save(struct AccountList* changed) {
    static struct AccountList written;
    int path = 1 - current_path;

    memcpy(changed->magic, magic, sizeof(magic));
    changed->version = list.version + 1;
    make_checksum(changed, changed->checksum);

    enum FatResult result = remove_file(paths[path]);
    if (result == FAT_OK) {
        result = fat_write_whole(volume, paths[path], (const uint8_t*) changed, sizeof(*changed));
    }
    if (result == FAT_OK && volume->other != NULL) {
        result = hide(paths[path]);
    }
    if (result == FAT_OK) {
        result = read_list(paths[path], &written);
    }
    if (result != FAT_OK) {
        remove_file(paths[path]);
        return fat_error(result);
    }

    // if this fails, the higher version still wins
    remove_file(paths[current_path]);
    list = *changed;
    current_path = path;

    // Btrfs and ext4 keep changes in memory for some seconds
    return volume->other == NULL || fat_set_clean(volume) ? NULL : fat_error(FAT_DEVICE_ERROR);
}

// Never one that was used before, or somebody new would get the files of somebody else. That
// is why the number of a deleted account stays in its place.
static uint16_t next_number(const struct AccountList* in) {
    uint16_t highest = FIRST_ACCOUNT_NUMBER - 1;

    for (int i = 0; i < MAX_ACCOUNTS; i++) {
        highest = in->accounts[i].number > highest ? in->accounts[i].number : highest;
    }
    return highest + 1;
}

const char* accounts_load(struct FatVolume* from) {
    static struct AccountList found;
    bool is_found = false;

    volume = from;
    memset(&list, 0, sizeof(list));
    for (int i = 0; i < 2; i++) {
        if (read_list(paths[i], &found) == FAT_OK && (!is_found || found.version > list.version)) {
            list = found;
            current_path = i;
            is_found = true;
        }
    }

    // before Folf-OS 3.3, they had no numbers
    for (uint32_t i = 0; i < list.count; i++) {
        if (list.accounts[i].number == 0) {
            list.accounts[i].number = next_number(&list);
        }
    }
    return is_found ? NULL : "the accounts are missing or damaged";
}

// ---- Accounts ----

static int find_number(const struct AccountList* in, const char* name) {
    for (uint32_t i = 0; i < in->count; i++) {
        if (same_name(in->accounts[i].name, name)) {
            return i;
        }
    }

    return -1;
}

static const char* set_password(struct Account* account, const char* password) {
    size_t length = strlen(password);

    if (length < MIN_PASSWORD || length >= PASSWORD_SIZE) {
        return "passwords need 4 to 63 letters";
    }

    random_bytes(account->salt, sizeof(account->salt));
    account->rounds = PASSWORD_ROUNDS;
    password_hash(password, account->salt, account->rounds, account->hash);
    return NULL;
}

const char* accounts_check_name(char* name) {
    size_t length = strlen(name);

    if (length == 0 || length >= ACCOUNT_NAME_SIZE) {
        return "names need 1 to 8 letters";
    }

    for (size_t i = 0; i < length; i++) {
        name[i] = to_lower(name[i]);
        if (!(name[i] >= 'a' && name[i] <= 'z') && !(name[i] >= '0' && name[i] <= '9')) {
            return "names can only have letters and numbers";
        }
    }

    return NULL;
}

static const char* make_home(const char* name, uint32_t number);

static const char* add_account(struct AccountList* to, const char* name, const char* password, bool is_admin) {
    struct Account account = { 0 };
    char checked[ACCOUNT_NAME_SIZE + 1] = { 0 };

    // one letter too many is enough for the check to notice
    for (size_t i = 0; i < ACCOUNT_NAME_SIZE && name[i] != '\0'; i++) {
        checked[i] = name[i];
    }
    const char* problem = accounts_check_name(checked);
    if (problem != NULL) {
        return problem;
    }
    if (find_number(to, checked) >= 0) {
        return "that account already exists";
    }
    if (to->count == MAX_ACCOUNTS) {
        return "there are too many accounts";
    }

    memcpy(account.name, checked, ACCOUNT_NAME_SIZE);
    account.is_admin = is_admin;
    account.number = next_number(to);
    problem = set_password(&account, password);
    if (problem == NULL) {
        problem = make_home(checked, account.number);
    }
    if (problem != NULL) {
        return problem;
    }

    to->accounts[to->count++] = account;
    return save(to);
}

const char* accounts_create(struct FatVolume* on, const char* name, const char* password) {
    static struct AccountList changed;

    volume = on;
    memset(&list, 0, sizeof(list));
    memset(&changed, 0, sizeof(changed));
    return add_account(&changed, name, password, true);
}

const char* accounts_add(const char* name, const char* password, bool is_admin) {
    static struct AccountList changed;

    changed = list;
    return add_account(&changed, name, password, is_admin);
}

// Without an admin, nobody could change anything.
static bool is_only_admin(int number) {
    int admins = 0;

    for (uint32_t i = 0; i < list.count; i++) {
        admins += list.accounts[i].is_admin;
    }
    return list.accounts[number].is_admin && admins == 1;
}

const char* accounts_remove(const char* name) {
    static struct AccountList changed;
    int number = find_number(&list, name);

    if (number < 0) {
        return "there is no such account";
    }
    if (is_only_admin(number)) {
        return "this is the only admin";
    }

    changed = list;
    changed.count--;
    changed.accounts[number] = changed.accounts[changed.count];
    changed.accounts[changed.count] = (struct Account) { .number = list.accounts[number].number };
    return save(&changed);
}

const char* accounts_set_password(const char* name, const char* password) {
    static struct AccountList changed;
    int number = find_number(&list, name);

    if (number < 0) {
        return "there is no such account";
    }

    changed = list;
    const char* problem = set_password(&changed.accounts[number], password);
    return problem != NULL ? problem : save(&changed);
}

const char* accounts_set_admin(const char* name, bool is_admin) {
    static struct AccountList changed;
    int number = find_number(&list, name);

    if (number < 0) {
        return "there is no such account";
    }
    if (!is_admin && is_only_admin(number)) {
        return "this is the only admin";
    }

    changed = list;
    changed.accounts[number].is_admin = is_admin;
    return save(&changed);
}

const struct Account* accounts_login(const char* name, const char* password) {
    static const struct Account nobody = { .rounds = PASSWORD_ROUNDS };
    const struct Account* account = accounts_find(name);
    const struct Account* checked = account != NULL ? account : &nobody;
    uint8_t hash[SHA256_SIZE];
    uint8_t different = 0;

    // do the same work for unknown names, so the time doesn't show who exists
    password_hash(password, checked->salt, checked->rounds, hash);
    for (int i = 0; i < SHA256_SIZE; i++) {
        different |= hash[i] ^ checked->hash[i];
    }

    return different == 0 ? account : NULL;
}

const struct Account* accounts_find(const char* name) {
    int number = find_number(&list, name);

    return number >= 0 ? &list.accounts[number] : NULL;
}

const struct Account* accounts_find_number(uint32_t number) {
    for (uint32_t i = 0; i < list.count; i++) {
        if (list.accounts[i].number == number) {
            return &list.accounts[i];
        }
    }
    return NULL;
}

int accounts_count() {
    return list.count;
}

const struct Account* accounts_get(int number) {
    return &list.accounts[number];
}

// An old one can be from a deleted account with the same name.
static enum FatResult give_home(const char* path, uint32_t number, bool is_new) {
    struct FatEntry entry;
    enum FatResult result = fat_find(volume, path, &entry);

    if (result == FAT_OK && entry.user != number) {
        result = fat_set_owner(volume, &entry, number, number);
    }
    if (result == FAT_OK && is_new) {
        result = fat_set_mode(volume, &entry, 0700);
    }
    return result;
}

static const char* make_home(const char* name, uint32_t number) {
    char path[6 + ACCOUNT_NAME_SIZE] = "/home/";
    enum FatResult result = fat_make_folder(volume, "/home");

    if (result == FAT_OK || result == FAT_EXISTS) {
        memcpy(path + 6, name, strlen(name) + 1);
        result = fat_make_folder(volume, path);
    }
    if ((result == FAT_OK || result == FAT_EXISTS) && volume->other != NULL) {
        result = give_home(path, number, result == FAT_OK);
    }

    return result == FAT_OK || result == FAT_EXISTS ? NULL : fat_error(result);
}

const char* accounts_make_home(const char* name) {
    const struct Account* account = accounts_find(name);

    return account != NULL ? make_home(name, account->number) : "there is no such account";
}
