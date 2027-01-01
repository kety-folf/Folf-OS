#include "login.h"
#include "gui.h"
#include "input.h"
#include "keyboard.h"
#include "login_screen.h"
#include "net.h"
#include "permissions.h"
#include "print.h"
#include "shell.h"
#include "string.h"
#include "system_update.h"
#include "timer.h"

static void print_problem(const char* problem) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(problem);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static bool ask_yes_or_no(const char* question) {
    print_str(question);
    print_str(" (y/n) ");

    char key = keyboard_read_char();
    print_char(key >= ' ' ? key : ' ');
    print_newline();
    return key == 'y' || key == 'Y';
}

// False if cancelled, by pressing Enter without a password.
static bool ask_new_password(char password[PASSWORD_SIZE]) {
    char again[PASSWORD_SIZE];

    while (1) {
        print_str("New password (Enter to cancel): ");
        input_read_password(password, PASSWORD_SIZE);
        if (password[0] == '\0') {
            return false;
        }
        if (strlen(password) < MIN_PASSWORD) {
            print_problem("It needs at least 4 letters.");
            continue;
        }

        print_str("Same password again: ");
        input_read_password(again, PASSWORD_SIZE);
        bool is_same = strcmp(password, again) == 0;
        memset(again, 0, sizeof(again));
        if (is_same) {
            return true;
        }
        print_problem("Those are different.");
    }
}

bool login_ask_new(char name[ACCOUNT_NAME_SIZE], char password[PASSWORD_SIZE]) {
    while (1) {
        print_str("Name (up to 8 letters, Enter to cancel): ");
        input_read_line(name, ACCOUNT_NAME_SIZE);
        if (name[0] == '\0') {
            return false;
        }

        const char* problem = accounts_check_name(name);
        if (problem == NULL) {
            return ask_new_password(password);
        }
        print_problem(problem);
    }
}

static void wait(uint64_t time) {
    uint64_t start = timer_ms();

    while (timer_ms() - start < time) {
        net_poll();
        timer_rest();
    }
}

static const struct Account* log_in_with_text() {
    char name[ACCOUNT_NAME_SIZE];
    char password[PASSWORD_SIZE];

    while (1) {
        print_str("\nName: ");
        input_read_line(name, sizeof(name));
        if (name[0] == '\0') {
            continue;
        }
        print_str("Password: ");
        input_read_password(password, sizeof(password));

        const struct Account* account = accounts_login(name, password);
        memset(password, 0, sizeof(password));
        if (account != NULL) {
            return account;
        }
        wait(WRONG_PASSWORD_WAIT);
        print_problem("Wrong name or password.");
    }
}

// Not every computer shows something in graphics mode, so it must be possible to stay
// on the text screen. After signing out of the desktop, the screen is still open.
static bool open_login_screen() {
    if (gui_is_open()) {
        return true;
    }
    print_str("\nStarting the login screen. To stay here, press any key now.\n");
    if (input_wait_for_key(DESKTOP_WAIT)) {
        return false;
    }

    const char* problem = gui_open();
    if (problem != NULL) {
        print_str("Can't show it: ");
        print_problem(problem);
    }
    return problem == NULL;
}

static const struct Account* log_in() {
    const struct Account* account;

    if (!open_login_screen()) {
        return log_in_with_text();
    }
    enum LoginEnd end = login_screen_run(system_update_notice(), &account);
    if (end == LOGIN_DONE) {
        return account;
    }
    gui_close();
    if (end != LOGIN_TEXT) {
        shell_leave(end == LOGIN_RESTART ? DESKTOP_RESTART : DESKTOP_SHUT_DOWN);
    }
    return log_in_with_text();
}

void login_run(struct Drive* installed_drive) {
    const struct Account* account = log_in();

    permissions_set_user(installed_drive, account->name, account->is_admin);
    const char* problem = accounts_make_home(account->name);
    if (problem != NULL) {
        print_str("Can't make your folder in /home: ");
        print_problem(problem);
    }
}

// ---- Commands ----

static bool has_accounts() {
    if (permissions_is_portable()) {
        print_problem("Accounts only work when Folf-OS is installed to a disk.");
        return false;
    }

    return true;
}

static bool check_admin() {
    if (!has_accounts()) {
        return false;
    }
    if (!permissions_is_admin()) {
        print_problem("Only an admin can do that.");
        return false;
    }

    return true;
}

static bool check_problem(const char* problem) {
    if (problem != NULL) {
        print_problem(problem);
    }

    return problem == NULL;
}

void command_whoami(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (permissions_is_portable()) {
        print_str("Portable mode: no account, everything is allowed\n");
        return;
    }
    print_str(permissions_user());
    print_str(permissions_is_admin() ? " (admin)\n" : "\n");
}

void command_users(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    if (!has_accounts()) {
        return;
    }
    for (int i = 0; i < accounts_count(); i++) {
        const struct Account* account = accounts_get(i);

        print_str(account->name);
        print_str(account->is_admin ? " (admin)\n" : "\n");
    }
}

void command_adduser(char* name, char* unused) {
    (void) unused;
    char password[PASSWORD_SIZE];

    if (!check_admin() || !check_problem(accounts_check_name(name))) {
        return;
    }
    if (accounts_find(name) != NULL) {
        print_problem("That account already exists.");
        return;
    }

    // from an account that was deleted
    struct Location home = { .path = "/home" };
    struct FatEntry entry;
    home.drive = permissions_installed_drive();
    if (location_add(home.path, name, strlen(name)) && fat_find(&home.drive->volume, home.path, &entry) == FAT_OK
        && !ask_yes_or_no("Their folder already exists. Give them the files in it?")) {
        return;
    }

    if (!ask_new_password(password)) {
        return;
    }
    bool is_admin = ask_yes_or_no("Make them an admin?");
    bool worked = check_problem(accounts_add(name, password, is_admin));
    memset(password, 0, sizeof(password));
    if (worked) {
        print_str("Added\n");
    }
}

void command_deluser(char* name, char* unused) {
    (void) unused;

    if (!check_admin()) {
        return;
    }
    if (same_name(name, permissions_user())) {
        print_problem("You can't delete your own account.");
        return;
    }
    if (check_problem(accounts_remove(name))) {
        print_str("Deleted. Their files are still in /home.\n");
    }
}

void command_passwd(char* name, char* unused) {
    (void) unused;
    char password[PASSWORD_SIZE];

    if (!has_accounts()) {
        return;
    }

    if (name == NULL || same_name(name, permissions_user())) {
        name = (char*) permissions_user();
        print_str("Password now: ");
        input_read_password(password, sizeof(password));
        if (accounts_login(name, password) == NULL) {
            wait(WRONG_PASSWORD_WAIT);
            print_problem("Wrong password.");
            return;
        }
    } else if (!check_admin()) {
        return;
    } else if (accounts_find(name) == NULL) {
        print_problem("There is no such account.");
        return;
    }

    if (ask_new_password(password) && check_problem(accounts_set_password(name, password))) {
        print_str("Changed\n");
    }
    memset(password, 0, sizeof(password));
}
