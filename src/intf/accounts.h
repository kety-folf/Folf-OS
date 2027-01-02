#pragma once

#include "fat.h"

#include <stdbool.h>
#include <stdint.h>

// The people who can use an installed Folf-OS. They are kept in the file
// /boot/accounts.a or /boot/accounts.b.

#define MAX_ACCOUNTS 16
#define ACCOUNT_NAME_SIZE 9 // 8 letters, so that it can be a FAT folder name
#define MIN_PASSWORD 4
#define FIRST_ACCOUNT_NUMBER 1000 // as on Linux

struct Account {
    char name[ACCOUNT_NAME_SIZE];
    uint8_t is_admin;
    uint16_t number; // what drives store to say who a file belongs to
    uint32_t rounds;
    uint8_t salt[16];
    uint8_t hash[32];
};

// These return what went wrong, or NULL if it worked.

// Read the accounts of an installed disk.
const char* accounts_load(struct FatVolume* volume);

// Start a new list with one admin, for a disk that is being installed.
const char* accounts_create(struct FatVolume* volume, const char* name, const char* password);

const char* accounts_add(const char* name, const char* password, bool is_admin);
const char* accounts_remove(const char* name);
const char* accounts_set_password(const char* name, const char* password);
const char* accounts_set_admin(const char* name, bool is_admin);

// Letters and numbers only. Changes the name to lower case.
const char* accounts_check_name(char* name);

// Get the account if the password is right, otherwise NULL.
const struct Account* accounts_login(const char* name, const char* password);

const struct Account* accounts_find(const char* name);
const struct Account* accounts_find_number(uint32_t number);
int accounts_count();
const struct Account* accounts_get(int number);

// Make sure that someone's folder in /home exists.
const char* accounts_make_home(const char* name);
