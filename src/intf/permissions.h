#pragma once

#include "accounts.h"
#include "fat.h"
#include "location.h"

#include <stdbool.h>

// Decides who can use which files. These only apply to the disk that Folf-OS is
// installed on:
//
//   /home/<you>       everything
//   /home/<others>    nothing
//   /boot             nothing
//   anywhere else     read
//
// Admins can do everything, except use the accounts file directly.

enum Access {
    ACCESS_READ, // also running a program, or listing a folder
    ACCESS_WRITE, // making, changing or deleting
};

// A service is someone else than the person at the computer, who may not even be there. Its
// tasks point to this.
struct Identity {
    char name[ACCOUNT_NAME_SIZE]; // whose files it can use, or empty for nobody
    bool is_admin;
    int service; // its number, or 0 for the manager
};

// Set who is using the computer. Without a disk (portable mode), everything is
// allowed.
void permissions_set_user(struct Drive* installed_drive, const char* name, bool is_admin);
void permissions_set_service_drive(struct Drive* installed_drive); // for those with an identity

// These are about the current task.

// Always call this before using a file for someone. FAT_NOT_ALLOWED if they
// can't.
enum FatResult permissions_check(const struct Location* location, enum Access access);

const char* permissions_user();
bool permissions_is_admin();
bool permissions_is_portable();
struct Drive* permissions_installed_drive(); // NULL in portable mode
