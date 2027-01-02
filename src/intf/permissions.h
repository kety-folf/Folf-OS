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
//
// ext4 and Btrfs know who a file belongs to and what others may do with it, so there that
// counts, with the same rules as on Linux.

enum Access {
    ACCESS_SEE, // that it is there, and how big it is
    ACCESS_READ, // also listing a folder
    ACCESS_RUN, // or go into a folder
    ACCESS_ENTER, // a folder, or run a file only if the drive says that it is a program
    ACCESS_WRITE, // changing what is in it, or making it
    ACCESS_NAME, // giving it a name, another name, or none
    ACCESS_OWN, // changing who can use it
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

// For something with fat_entry.has_access: does it belong to this user? Also true for admins.
bool permissions_is_owner(const struct FatEntry* entry);
bool permissions_can_enter(const struct FatVolume* volume, const struct FatEntry* folder); // as the drive says

// Every user has a number, which is what drives store. Linux calls number 0 root.
#define USER_ROOT 0
#define USER_NOBODY 65534
uint32_t permissions_user_number();
bool permissions_get_owner(uint32_t* user, uint32_t* group); // of new files, for fat_use_owner

const char* permissions_user();
bool permissions_is_admin();
bool permissions_is_portable();
struct Drive* permissions_installed_drive(); // NULL in portable mode
