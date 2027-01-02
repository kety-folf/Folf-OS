#pragma once

#include "window.h"

// Questions that fill the whole window. Page is the title at the top.

// Ask for a text. What was wrong before can be NULL. False if they changed their mind.
bool settings_ask(const char* page, const char* title, const char* question, const char* wrong, char* answer, size_t size, bool is_secret);

#define FIELD_SIZE 50

struct Field {
    const char* name;
    size_t size; // of the longest text, with its end. At most FIELD_SIZE.
    char text[FIELD_SIZE];
};

// Ask for several texts at once, that can already have something in them. Chosen is where to
// start, and stays at the last one. False if they changed their mind.
bool settings_ask_fields(const char* page, const char* title, struct Field* fields, int count, int* chosen, const char* wrong);
