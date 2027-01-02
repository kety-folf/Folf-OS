#pragma once

#include "folf.h"

// Links, owners and permissions. Only ext4 and Btrfs drives have those. This needs Folf-OS 3.3.
// Results below 0 are problems.

#define PROBLEM_NO_LINKS -14 // this drive can't have links, owners or permissions

struct PathDetails {
    uint32_t has_access; // the next four are known
    uint32_t mode; // who can do what, like 0644
    uint32_t user;
    uint32_t group;
    uint32_t names; // how many the file has
    uint32_t is_link;
    char user_name[16];
    char group_name[16];
    char target[256]; // where a link leads to
};

int64_t path_details(const char* path, struct PathDetails* details); // about a link itself

// A link is a small file with the path of something else. Opening it opens that.
int64_t link_make(const char* target, const char* path);
int64_t path_add_name(const char* file, const char* path); // the same file, also in another place

int64_t path_set_mode(const char* path, uint32_t mode);
int64_t path_set_user(const char* path, uint32_t user); // only admins can do that
int64_t path_set_group(const char* path, uint32_t group);
