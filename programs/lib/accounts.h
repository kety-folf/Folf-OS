#pragma once

#include "folf.h"

// The accounts of Folf-OS, for the settings app. For Folf-OS 1.8 or newer. Every change
// needs the password of the person who is logged in, and the kernel checks it.

#define ACCOUNTS_MOST 16
#define ACCOUNT_NAME_SIZE 9
#define ACCOUNT_PASSWORD_SIZE 64
#define ACCOUNT_MIN_PASSWORD 4

struct AccountItem {
    char name[ACCOUNT_NAME_SIZE];
    uint8_t is_admin;
    uint8_t is_you;
};

enum AccountAction {
    ACCOUNT_ADD, // with is_admin
    ACCOUNT_REMOVE, // their files stay
    ACCOUNT_PASSWORD,
    ACCOUNT_ADMIN, // also with is_admin
};

struct AccountChange {
    char your_password[ACCOUNT_PASSWORD_SIZE];
    char name[16]; // the account to change
    char password[ACCOUNT_PASSWORD_SIZE]; // the new one
    uint32_t is_admin;
    uint32_t keep_files; // a new account may get files that are in its folder already
    char problem[64]; // what went wrong, if the result is ACCOUNT_PROBLEM
};

#define ACCOUNT_HAS_FILES 1 // nothing changed. Ask, and try again with keep_files.
#define ACCOUNT_PROBLEM -65

int accounts_get(struct AccountItem accounts[ACCOUNTS_MOST]); // how many, or a problem below 0
int64_t accounts_change(enum AccountAction action, struct AccountChange* change); // 0 if it worked
