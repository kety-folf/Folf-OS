#pragma once

#include "folf.h"

// Parts of a bigger text, and memory that can get bigger.

struct Text {
    const char* at;
    size_t size;
};

bool text_is(struct Text text, const char* other);
bool text_same(struct Text a, struct Text b);
struct Text text_trim(struct Text text); // without spaces around it
void print_text(struct Text text);

// Take everything before the next such character off the start of a text. False if
// nothing is left.
bool text_next(struct Text* rest, char end, struct Text* part);

// Letters like A and a are the same in the names of files.
bool same_path(const char* a, const char* b);

// Get memory. The program ends if there isn't enough.
void* need_memory(size_t size);

struct Buffer {
    char* data; // has a zero after it
    size_t size;
    size_t room;
};

void buffer_make_room(struct Buffer* buffer, size_t room); // keeps what is in it
void buffer_add(struct Buffer* buffer, struct Text text);
void buffer_add_text(struct Buffer* buffer, const char* text);

// Whole files. Results below 0 are problems. Writing replaces what was there.
int64_t read_file(const char* path, struct Buffer* buffer);
int64_t write_file(const char* path, const void* data, size_t size);
