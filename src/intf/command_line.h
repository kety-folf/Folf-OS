#pragma once

#include <stdbool.h>

// Splits a typed line like:  cat "my notes.txt" | sort > sorted.txt &

#define MAX_PROGRAMS_IN_LINE 8

struct CommandLine {
    char* parts[MAX_PROGRAMS_IN_LINE]; // each with its arguments
    int count;
    char* input; // the file to read from, or NULL
    char* output; // the file to write to, or NULL
    bool is_adding; // ">>": keep what is in the file
    bool is_background;
};

// Changes the line, and the result points into it. Returns what is wrong, or NULL.
const char* command_line_split(char* line, struct CommandLine* result);

// Take the next word from a part. Names with spaces can be in "quotes".
bool command_line_next_word(char** line, char** word);
