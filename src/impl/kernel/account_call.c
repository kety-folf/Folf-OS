#include "account_call.h"
#include "open_files.h"
#include "permissions.h"
#include "string.h"
#include "tasks.h"
#include "timer.h"
#include "user_memory.h"

#define WRONG_PASSWORD_WAIT 2000

// A program can do everything that the person who runs it can do. Accounts are more
// important than that: a bad program could add an admin for itself. So each change needs
// the password of that person, and the kernel checks it.

static bool is_checking = false; // only one at a time, or many programs could guess faster

int64_t account_call_list(uint64_t address, uint64_t room) {
    int count = permissions_is_portable() ? 0 : accounts_count();

    if (room < (uint64_t) count) {
        count = room;
    }
    if (!user_memory_check(address, count * sizeof(struct AccountItem), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    for (int i = 0; i < count; i++) {
        const struct Account* account = accounts_get(i);
        struct AccountItem item = { .is_admin = account->is_admin, .is_you = same_name(account->name, permissions_user()) };

        memcpy(item.name, account->name, ACCOUNT_NAME_SIZE);
        memcpy((struct AccountItem*) address + i, &item, sizeof(item));
    }
    return count;
}

// Does this name have a folder, from an account that was deleted?
static bool has_files(const char* name) {
    struct Location home = { .drive = permissions_installed_drive(), .path = "/home" };
    struct FatEntry entry;

    return location_add(home.path, name, strlen(name)) && fat_find(&home.drive->volume, home.path, &entry) == FAT_OK;
}

static bool is_your_password(const char* password) {
    if (accounts_login(permissions_user(), password) != NULL) {
        return true;
    }

    uint64_t start = timer_ms();
    while (timer_ms() - start < WRONG_PASSWORD_WAIT && !tasks_current()->is_stop_wanted) {
        timer_rest();
    }
    return false;
}

// Returns what went wrong, or NULL.
static const char* change(uint64_t what, struct AccountChange* change, bool* must_ask) {
    bool is_you = same_name(change->name, permissions_user());

    if (permissions_is_portable()) {
        return "portable mode has no accounts";
    }
    if (!permissions_is_admin() && !(what == ACCOUNT_PASSWORD && is_you)) {
        return "only an admin can do that";
    }
    if (what == ACCOUNT_REMOVE && is_you) {
        return "you can't delete your own account";
    }
    if (what == ACCOUNT_ADMIN && is_you) {
        return "you can't change that for yourself";
    }
    if (is_checking) {
        return "another program is changing accounts";
    }

    is_checking = true;
    bool is_right = is_your_password(change->your_password);
    is_checking = false;
    if (!is_right) {
        return "that is not your password";
    }

    switch (what) {
        case ACCOUNT_ADD: {
            const char* problem = accounts_check_name(change->name);
            if (problem != NULL) {
                return problem;
            }
            if (accounts_find(change->name) == NULL && !change->keep_files && has_files(change->name)) {
                *must_ask = true;
                return NULL;
            }
            return accounts_add(change->name, change->password, change->is_admin != 0);
        }
        case ACCOUNT_REMOVE: return accounts_remove(change->name);
        case ACCOUNT_PASSWORD: return accounts_set_password(change->name, change->password);
        default: return accounts_set_admin(change->name, change->is_admin != 0);
    }
}

int64_t account_call_change(uint64_t what, uint64_t address) {
    struct AccountChange* from = (struct AccountChange*) address;
    struct AccountChange copy; // the program can't change this one meanwhile
    bool must_ask = false;

    if (!user_memory_check(address, sizeof(copy), true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    // what runs in the background shouldn't try passwords
    if (what > ACCOUNT_ADMIN || !tasks_is_foreground()) {
        return PROBLEM_BAD_CALL;
    }
    memcpy(&copy, from, sizeof(copy));
    copy.your_password[sizeof(copy.your_password) - 1] = '\0';
    copy.name[sizeof(copy.name) - 1] = '\0';
    copy.password[sizeof(copy.password) - 1] = '\0';

    const char* problem = change(what, &copy, &must_ask);
    memset(&copy, 0, sizeof(copy));
    if (problem != NULL) {
        size_t length = strlen(problem);

        length = length < sizeof(from->problem) ? length : sizeof(from->problem) - 1;
        memcpy(from->problem, problem, length);
        from->problem[length] = '\0';
        return PROBLEM_ACCOUNT;
    }
    return must_ask;
}
