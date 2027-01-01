#pragma once

#include "sha256.h"

#include <stdint.h>

// The signed list of all packages, made by tools/packages.py. It looks like
//
//   folf-packages 1
//   signature <of everything after this line>
//   number 7
//   package hello 1.0 8544 <SHA-256 of the file> Says hello
//
// The number goes up with every new list.

#define PACKAGE_LIST_SIZE 32768 // the biggest it can be
#define MAX_PACKAGES 100
#define MAX_PACKAGE_SIZE (16 * 1024 * 1024)

struct Package {
    char name[9]; // small letters and numbers only
    char version[9];
    char description[46];
    uint32_t size;
    uint8_t hash[SHA256_SIZE];
};

struct PackageList {
    uint64_t number;
    int count;
    struct Package packages[MAX_PACKAGES];
};

// Check the signature and read the list. Returns what is wrong, or NULL.
const char* package_list_read(const char* text, uint32_t size, const uint8_t public_key[32], struct PackageList* list);

// Find a package by its name, or NULL.
const struct Package* package_list_find(const struct PackageList* list, const char* name);
