#include "users.h"
#include "accounts.h"
#include "window.h"

#define TITLE "Settings - users"
#define FIRST_ROW 2
#define ROWS_BELOW 5 // space, two rows of buttons, space, message

// What a click gives
#define KEY_FIRST_USER 1000
#define KEY_YES 'y'
#define KEY_NO 'n'

static struct AccountItem accounts[ACCOUNTS_MOST];
static int count;
static int chosen;
static bool is_admin; // the person who uses this
static const char* message;
static struct AccountChange change;

// ---- Questions ----

static void clear_change() {
    memset(&change, 0, sizeof(change));
}

// Write two texts after each other.
static void join(char* to, size_t size, const char* first, const char* second) {
    size_t length = 0;

    for (; *first != '\0' && length + 1 < size; first++) {
        to[length++] = *first;
    }
    for (; *second != '\0' && length + 1 < size; second++) {
        to[length++] = *second;
    }
    to[length] = '\0';
}

// Ask for a text. What was wrong before can be NULL. False if they changed their mind.
static bool ask(const char* title, const char* question, const char* wrong, char* answer, size_t size, bool is_secret) {
    size_t length = 0;

    memset(answer, 0, size);
    while (true) {
        int room = window_columns - 4;
        int first = (int) length > room ? (int) length - room : 0; // show the end of a long one

        window_clear(TITLE);
        window_text(1, 2, title, WHITE, BLACK);
        window_text(1, 4, question, LIGHT_GRAY, BLACK);
        for (int i = 0; i <= room; i++) {
            char letter[2] = " ";

            if (first + i < (int) length) {
                letter[0] = is_secret ? '*' : answer[first + i];
            } else if (first + i == (int) length) {
                letter[0] = '_';
            }
            window_text(1 + i, 5, letter, WHITE, BLUE);
        }
        if (wrong != NULL) {
            window_text(1, 7, wrong, YELLOW, BLACK);
        }
        window_button(window_button(1, 9, "OK", '\n', true), 9, "Cancel", KEY_ESCAPE, false);
        window_show();

        int key = window_read_key();
        if (key == '\n' && length > 0) {
            return true;
        }
        if (key == KEY_ESCAPE) {
            memset(answer, 0, size);
            return false;
        }
        if (key == '\b' && length > 0) {
            answer[--length] = '\0';
        } else if (key >= ' ' && key < 127 && length + 1 < size) {
            answer[length++] = key;
        }
    }
}

// Returns KEY_YES, KEY_NO or KEY_ESCAPE.
static int ask_yes_or_no(const char* title, const char* question, const char* more) {
    while (true) {
        window_clear(TITLE);
        window_text(1, 2, title, WHITE, BLACK);
        window_text(1, 4, question, LIGHT_GRAY, BLACK);
        window_text(1, 5, more, LIGHT_GRAY, BLACK);
        int column = window_button(1, 7, "Yes", KEY_YES, false);
        column = window_button(column, 7, "No", KEY_NO, false);
        window_button(column, 7, "Cancel", KEY_ESCAPE, false);
        window_row(window_rows - 1, "Y, N, or Esc to cancel.", LIGHT_GRAY, BLACK);
        window_show();

        int key = window_read_key();
        if (key == KEY_YES || key == KEY_NO || key == KEY_ESCAPE) {
            return key;
        }
    }
}

static bool ask_new_password(const char* title) {
    char again[ACCOUNT_PASSWORD_SIZE];
    const char* wrong = NULL;

    while (ask(title, "New password:", wrong, change.password, sizeof(change.password), true)) {
        if (strlen(change.password) < ACCOUNT_MIN_PASSWORD) {
            wrong = "It needs at least 4 letters.";
            continue;
        }
        if (!ask(title, "The same again:", NULL, again, sizeof(again), true)) {
            return false;
        }
        bool is_same = strcmp(change.password, again) == 0;
        memset(again, 0, sizeof(again));
        if (is_same) {
            return true;
        }
        wrong = "Those were not the same.";
    }
    return false;
}

// Ask who this is, and then really do it.
static void apply(const char* title, enum AccountAction action, const char* done) {
    static char problem[sizeof(change.problem) + 20];
    int64_t result;

    if (!ask(title, "Your own password, to be sure it is you:", NULL, change.your_password, sizeof(change.your_password), true)) {
        return;
    }
    while (true) {
        window_clear(TITLE);
        window_text(1, 2, title, WHITE, BLACK);
        window_text(1, 4, "One moment...", LIGHT_GRAY, BLACK);
        window_show();
        result = accounts_change(action, &change);
        if (result != ACCOUNT_HAS_FILES) {
            break;
        }
        if (ask_yes_or_no(title, "There is a folder from an old account", "with this name. Give them its files?") != KEY_YES) {
            return;
        }
        change.keep_files = true;
    }
    if (result == 0) {
        message = done;
    } else if (result == ACCOUNT_PROBLEM) {
        join(problem, sizeof(problem), "Not changed: ", change.problem);
        message = problem;
    } else {
        message = "That didn't work.";
    }
}

// ---- What can be changed ----

static void add() {
    char title[40];

    if (!ask("Add an account", "Name, 1 to 8 letters or numbers:", NULL, change.name, ACCOUNT_NAME_SIZE, false)) {
        return;
    }
    for (char* letter = change.name; *letter != '\0'; letter++) {
        bool is_capital = *letter >= 'A' && *letter <= 'Z';

        *letter = is_capital ? *letter + 32 : *letter;
        if (!(*letter >= 'a' && *letter <= 'z') && !(*letter >= '0' && *letter <= '9')) {
            message = "Names can only have letters and numbers.";
            return;
        }
    }
    for (int i = 0; i < count; i++) {
        if (strcmp(accounts[i].name, change.name) == 0) {
            message = "That account already exists.";
            return;
        }
    }
    join(title, sizeof(title), "Add ", change.name);
    if (!ask_new_password(title)) {
        return;
    }
    int answer = ask_yes_or_no(title, "Make them an admin? Admins can change", "everything, also the files of others.");
    if (answer != KEY_ESCAPE) {
        change.is_admin = answer == KEY_YES;
        apply(title, ACCOUNT_ADD, "Added.");
    }
}

static void set_password(const struct AccountItem* account) {
    char title[40];

    join(title, sizeof(title), "A new password for ", account->name);
    if (ask_new_password(title)) {
        apply(title, ACCOUNT_PASSWORD, "The password is changed.");
    }
}

static void set_admin(const struct AccountItem* account) {
    char title[40];

    if (account->is_you) {
        message = "You can't change that for yourself.";
        return;
    }
    join(title, sizeof(title), account->is_admin ? "No longer an admin: " : "Make an admin: ", account->name);
    change.is_admin = !account->is_admin;
    apply(title, ACCOUNT_ADMIN, change.is_admin ? "They are an admin now." : "They are a normal user now.");
}

static void delete(const struct AccountItem* account) {
    char title[40];

    if (account->is_you) {
        message = "You can't delete your own account.";
        return;
    }
    join(title, sizeof(title), "Delete ", account->name);
    if (ask_yes_or_no(title, "Delete this account?", "The files stay in /home.") == KEY_YES) {
        apply(title, ACCOUNT_REMOVE, "Deleted. Their files are still there.");
    }
}

// ---- The list ----

static void load() {
    count = accounts_get(accounts);
    if (count < 0) {
        count = 0;
    }
    is_admin = false;
    for (int i = 0; i < count; i++) {
        is_admin |= accounts[i].is_you && accounts[i].is_admin;
    }
    if (chosen >= count) {
        chosen = count > 0 ? count - 1 : 0;
    }
}

static void choose_yourself() {
    for (int i = 0; i < count; i++) {
        chosen = accounts[i].is_you ? i : chosen;
    }
}

static void draw() {
    int room = window_rows - FIRST_ROW - ROWS_BELOW;
    int first = chosen >= room ? chosen - room + 1 : 0;
    int shown = count - first < room ? count - first : room;
    int row = FIRST_ROW + shown + 1;
    int column = 1;

    window_clear(TITLE);
    for (int i = first; i < first + shown; i++) {
        bool is_chosen = i == chosen;
        int at = FIRST_ROW + i - first;

        window_text(1, at, "                              ", WHITE, is_chosen ? BLUE : BLACK);
        window_text(2, at, accounts[i].name, WHITE, is_chosen ? BLUE : BLACK);
        window_text(12, at, accounts[i].is_admin ? "admin" : "", is_chosen ? WHITE : LIGHT_GRAY, is_chosen ? BLUE : BLACK);
        window_text(19, at, accounts[i].is_you ? "this is you" : "", is_chosen ? WHITE : LIGHT_GRAY, is_chosen ? BLUE : BLACK);
        if (is_admin) {
            window_area(1, at, 30, 1, KEY_FIRST_USER + i);
        }
    }
    if (count == 0) {
        window_text(1, FIRST_ROW, "Portable mode has no accounts.", LIGHT_GRAY, BLACK);
    } else if (is_admin) {
        column = window_button(column, row, "Add...", 'a', false);
        column = window_button(column, row, "Password...", 'p', false);
        window_button(column, row, "Delete...", 'd', false);
        row++;
        column = window_button(1, row, accounts[chosen].is_admin ? "Make normal user" : "Make admin", 'm', false);
    } else {
        column = window_button(column, row, "Change my password...", 'p', false);
    }
    window_button(column, row, "Back", KEY_ESCAPE, false);
    if (message != NULL) {
        window_row(window_rows - 1, message, YELLOW, BLACK);
    } else {
        window_row(window_rows - 1, is_admin ? "Arrows, A, P, D and M. Esc goes back." : "P, or Esc to go back.", LIGHT_GRAY, BLACK);
    }
    window_show();
}

void users_show() {
    message = NULL;
    load();
    choose_yourself();
    while (true) {
        draw();
        int key = window_read_key();

        if (key == KEY_ESCAPE || key == 'q') {
            return;
        }
        if (key == KEY_CHANGED || count == 0) {
            continue;
        }
        message = NULL;
        clear_change();
        memcpy(change.name, accounts[chosen].name, ACCOUNT_NAME_SIZE);
        if (key == 'p') {
            set_password(&accounts[chosen]);
        } else if (is_admin && key >= KEY_FIRST_USER && key < KEY_FIRST_USER + count) {
            chosen = key - KEY_FIRST_USER;
        } else if (is_admin && key == KEY_UP && chosen > 0) {
            chosen--;
        } else if (is_admin && key == KEY_DOWN && chosen + 1 < count) {
            chosen++;
        } else if (is_admin && key == 'a') {
            add();
        } else if (is_admin && key == 'm') {
            set_admin(&accounts[chosen]);
        } else if (is_admin && key == 'd') {
            delete(&accounts[chosen]);
        }
        clear_change(); // passwords shouldn't stay in memory
        load();
    }
}
