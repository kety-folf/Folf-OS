#pragma once

#include "accounts.h"
#include "drives.h"
#include "sha256.h"

#include <stdbool.h>

// Ask for the name and password of a new account. False if cancelled.
bool login_ask_new(char name[ACCOUNT_NAME_SIZE], char password[PASSWORD_SIZE]);

// Wait until someone logs in, and give them their permissions.
void login_run(struct Drive* installed_drive);

// Shell commands. They get the words typed after the name, or NULL.
void command_whoami(char* unused1, char* unused2);
void command_users(char* unused1, char* unused2);
void command_adduser(char* name, char* unused);
void command_deluser(char* name, char* unused);
void command_passwd(char* name, char* unused);
