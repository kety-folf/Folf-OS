#pragma once

#include "accounts.h"
#include "location.h"

#include <stdbool.h>
#include <stddef.h>

// The text file of a service, like /boot/services/web.txt:
//
//   # anything after this sign is for people
//   run /programs/web 80
//   after network files
//   user web
//   folder /home/web
//   restart yes
//   start boot
//
// Only the first one is needed. "after" can name other services, and "network". "start" is
// boot or hand.

#define SERVICE_FILE_SIZE 2048 // the longest text
#define SERVICE_NAME_SIZE 24
#define SERVICE_LINE_SIZE 256

struct ServiceFile {
    char run[SERVICE_LINE_SIZE];
    char after[SERVICE_LINE_SIZE]; // names with a space between them, or empty
    char user[ACCOUNT_NAME_SIZE]; // or empty for nobody
    char folder[PATH_SIZE]; // or empty
    bool is_restarted;
    bool starts_at_boot;
};

// Returns what is wrong, or NULL. Line gets the number of the line with the problem, or 0.
const char* service_file_read(const char* text, size_t size, struct ServiceFile* file, int* line);

// The same text, but with another "start" line. Returns its size, or 0 if it gets too long.
size_t service_file_set_start(const char* text, size_t size, bool starts_at_boot, char result[SERVICE_FILE_SIZE]);

// Letters, digits, - and _, and not a word that means something else.
bool service_file_is_name(const char* name);
