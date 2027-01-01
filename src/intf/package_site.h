#pragma once

#include "drives.h"
#include "new_file.h"
#include "sha256.h"

#include <stdbool.h>
#include <stdint.h>

// Get files from the site with packages and new versions of Folf-OS.

// The drive that programs and settings are on
struct Drive* package_site_drive();

// Connect to the network. Prints what is wrong, if anything.
bool package_site_connect();

// Get a small file. Returns what went wrong, or NULL.
const char* package_site_get_text(const char* name, char* text, uint32_t max_size, uint32_t* size);

// Add a file to a new one on the disk, and check that it is the right one.
const char* package_site_get_file(const uint8_t hash[SHA256_SIZE], uint32_t size, struct NewFile* file);

// The hash of a file on the disk
enum FatResult package_site_hash(struct FatVolume* volume, const struct FatEntry* entry, uint8_t hash[SHA256_SIZE]);

// Read the start of a file as text. False if there is no such file.
bool package_site_read_setting(const char* path, char* text, uint32_t size);

void package_site_print_problem(const char* name, const char* problem);
