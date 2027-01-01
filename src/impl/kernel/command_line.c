#include "command_line.h"
#include "string.h"

#include <stddef.h>

bool command_line_next_word(char** line, char** word) {
    char* position = *line;
    char end = ' ';

    while (*position == ' ') {
        position++;
    }
    if (*position == '\0') {
        *line = position;
        return false;
    }
    if (*position == '"') {
        end = '"';
        position++;
    }

    *word = position;
    while (*position != '\0' && *position != end) {
        position++;
    }
    if (*position != '\0') {
        *position++ = '\0';
    }

    *line = position;
    return true;
}

static bool is_empty(const char* text) {
    while (*text == ' ') {
        text++;
    }
    return *text == '\0';
}

static bool is_sign(char character) {
    return character == '|' || character == '<' || character == '>';
}

// Take the file name after a sign, or NULL if there is none. If another sign comes
// right after it, that one is still needed, and becomes the end of the name later.
static char* take_name(char* name, char** end) {
    bool is_quoted;

    while (*name == ' ') {
        name++;
    }
    is_quoted = *name == '"';
    name += is_quoted;

    char* position = name;
    while (*position != '\0' && (is_quoted ? *position != '"' : *position != ' ' && !is_sign(*position))) {
        position++;
    }
    bool is_empty_name = position == name;
    if (*position != '\0' && (is_quoted || !is_sign(*position))) {
        *position++ = '\0';
    }
    *end = position;
    return is_empty_name ? NULL : name;
}

// Remove "&" at the end, if it is a word of its own.
static bool take_background(char* line) {
    size_t length = strlen(line);

    while (length > 0 && line[length - 1] == ' ') {
        length--;
    }
    if (length < 2 || line[length - 1] != '&' || line[length - 2] != ' ') {
        return false;
    }
    line[length - 1] = '\0';
    return true;
}

const char* command_line_split(char* line, struct CommandLine* result) {
    bool is_quoted = false;
    bool had_name = false; // after a file name, only another sign can come

    *result = (struct CommandLine) { .parts = { line }, .count = 1 };
    result->is_background = take_background(line);

    for (char* position = line; *position != '\0';) {
        char sign = *position;

        if (sign == '"') {
            is_quoted = !is_quoted;
        }
        if (is_quoted || !is_sign(sign)) {
            if (had_name && sign != ' ') {
                return "a file name after < or > must come last";
            }
            position++;
            continue;
        }

        if (sign == '|') {
            if (result->output != NULL) {
                return "> can only be after the last program";
            }
            if (result->count == MAX_PROGRAMS_IN_LINE) {
                return "too many programs in one line";
            }
            *position++ = '\0';
            result->parts[result->count++] = position;
            had_name = false;
            continue;
        }

        char** name = sign == '<' ? &result->input : &result->output;
        if (*name != NULL) {
            return "only one file can be read, and one written";
        }
        if (sign == '<' && result->count > 1) {
            return "< can only be after the first program";
        }
        bool is_adding = sign == '>' && position[1] == '>';
        if (is_adding) {
            *position++ = '\0';
            result->is_adding = true;
        }
        *position++ = '\0';
        *name = take_name(position, &position);
        if (*name == NULL) {
            return "there is no file name after < or >";
        }
        had_name = true;
    }

    if (result->count == 1 && result->input == NULL && result->output == NULL && is_empty(line)) {
        result->count = 0;
        return NULL;
    }
    for (int i = 0; i < result->count; i++) {
        if (is_empty(result->parts[i])) {
            return "there must be a program on both sides of |";
        }
    }
    return NULL;
}
