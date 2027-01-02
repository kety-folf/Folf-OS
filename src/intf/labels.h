#pragma once

#include "location.h"

#include <stdint.h>

// Links, owners and permissions, for the shell and for our own programs. Only ext4 and Btrfs
// have these; on other drives the results are FAT_NO_LABELS. All of this checks what the
// user may do. The locations come from location_find_name, so they can be links.

enum FatResult labels_make_link(const struct Location* location, const char* target);
enum FatResult labels_add_name(const struct Location* file, const struct Location* location); // one more for a file
enum FatResult labels_set_mode(const struct Location* location, uint32_t mode);
enum FatResult labels_set_owner(const struct Location* location, uint32_t user, uint32_t group);

// Find where a link leads to. An entry in a folder isn't followed by itself.
enum FatResult labels_follow(const struct Location* folder, const struct FatEntry* link, struct FatEntry* entry);

#define USER_TEXT_SIZE 16
#define MODE_TEXT_SIZE 11
void labels_user_text(uint32_t number, char text[USER_TEXT_SIZE]); // "kety", "root" or "1003"
void labels_mode_text(const struct FatEntry* entry, char text[MODE_TEXT_SIZE]); // "drwxr-xr-x"

// ---- Calls of programs ----

// Programs have this too (see programs/lib/links.h), so it must never change.
struct PathDetails {
    uint32_t has_access; // the next four are known
    uint32_t mode; // 0644
    uint32_t user;
    uint32_t group;
    uint32_t names;
    uint32_t is_link;
    char user_name[USER_TEXT_SIZE];
    char group_name[USER_TEXT_SIZE];
    char target[256]; // of a link
};

enum PathChange {
    PATH_MODE,
    PATH_USER,
    PATH_GROUP,
};

int64_t labels_call_details(uint64_t path_address, uint64_t address);
int64_t labels_call_link(uint64_t target_address, uint64_t path_address, uint64_t is_name); // or a second name
int64_t labels_call_change(uint64_t path_address, uint64_t what, uint64_t value);
