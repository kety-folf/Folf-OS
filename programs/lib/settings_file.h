#pragma once

#include "window.h"

// settings.txt in the folder of each person. Each line is a name, a space and a value.

#define SETTINGS_SIZE 1024

struct SettingsFile {
    char path[PATH_SIZE];
    char text[SETTINGS_SIZE];
};

// False if it can't have one. Without a file, it is empty.
bool settings_open(struct SettingsFile* file);

// The same with another file there, for a program that has a lot to remember.
bool settings_open_own(struct SettingsFile* file, const char* name);

// False if there is no such line.
bool settings_get(const struct SettingsFile* file, const char* name, char* value, size_t size);

// Change a line or add it. NULL removes it.
void settings_set(struct SettingsFile* file, const char* name, const char* value);

bool settings_save(const struct SettingsFile* file);
