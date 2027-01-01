#pragma once

#include "accounts.h"
#include "sha256.h"

// System calls for the Users page of the settings app. These structures must match
// those in programs/lib/accounts.h.

struct AccountItem {
    char name[ACCOUNT_NAME_SIZE];
    uint8_t is_admin;
    uint8_t is_you;
};

#define ACCOUNT_ADD 0 // with is_admin
#define ACCOUNT_REMOVE 1 // their files stay
#define ACCOUNT_PASSWORD 2
#define ACCOUNT_ADMIN 3 // also with is_admin

struct AccountChange {
    char your_password[PASSWORD_SIZE]; // of who is logged in
    char name[16]; // the account to change
    char password[PASSWORD_SIZE]; // the new one
    uint32_t is_admin;
    uint32_t keep_files; // a new account may get files that are in its folder already
    char problem[64]; // the kernel writes here what went wrong
};

// Get the accounts. Returns how many there are, which is 0 in portable mode.
int64_t account_call_list(uint64_t address, uint64_t room);

// Returns 0, or 1 if there are files already and nothing was changed, or PROBLEM_ACCOUNT
// with the reason in the structure, or another problem.
int64_t account_call_change(uint64_t what, uint64_t address);
