#include "service_file.h"
#include "string.h"

static bool is_space(char letter) {
    return letter == ' ' || letter == '\t' || letter == '\r';
}

bool service_file_is_name(const char* name) {
    size_t length = 0;

    for (; name[length] != '\0'; length++) {
        char letter = to_lower(name[length]);
        bool is_plain = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9');

        if (length + 1 == SERVICE_NAME_SIZE || (!is_plain && (length == 0 || (letter != '-' && letter != '_')))) {
            return false;
        }
    }
    return length > 0 && !same_name(name, "network");
}

// Find the word at the start of a line, and what comes after it.
static void split(const char* text, size_t length, size_t* word, size_t* word_length, size_t* value) {
    size_t i = 0;

    while (i < length && is_space(text[i])) {
        i++;
    }
    *word = i;
    while (i < length && !is_space(text[i])) {
        i++;
    }
    *word_length = i - *word;
    while (i < length && is_space(text[i])) {
        i++;
    }
    *value = i;
}

static size_t line_length(const char* text, size_t size, size_t start) {
    size_t end = start;

    while (end < size && text[end] != '\n') {
        end++;
    }
    return end - start;
}

static bool is_word(const char* text, size_t length, const char* word) {
    return length == strlen(word) && memcmp(text, word, length) == 0;
}

// Yes or no, or two other words that mean them
static const char* read_choice(const char* value, const char* yes, const char* no, bool* result, const char* problem) {
    if (strcmp(value, yes) != 0 && strcmp(value, no) != 0) {
        return problem;
    }
    *result = strcmp(value, yes) == 0;
    return NULL;
}

static const char* copy(const char* value, char* to, size_t size) {
    if (to[0] != '\0') {
        return "this word is there twice";
    }
    if (strlen(value) >= size) {
        return "this is too long";
    }
    memcpy(to, value, strlen(value) + 1);
    return NULL;
}

static const char* check_after(const char* value) {
    size_t length = strlen(value);

    for (size_t start = 0; start < length;) {
        char name[SERVICE_NAME_SIZE];
        size_t word, word_length, next;

        split(value + start, length - start, &word, &word_length, &next);
        if (word_length == 0) {
            break;
        }
        if (word_length >= sizeof(name)) {
            return "that is not the name of a service";
        }
        memcpy(name, value + start + word, word_length);
        name[word_length] = '\0';
        if (strcmp(name, "network") != 0 && !service_file_is_name(name)) {
            return "that is not the name of a service";
        }
        start += next;
    }
    return NULL;
}

static const char* read_line(const char* word, size_t word_length, const char* value, struct ServiceFile* file) {
    if (value[0] == '\0') {
        return "something is missing after this word";
    }
    if (is_word(word, word_length, "run")) {
        return copy(value, file->run, sizeof(file->run));
    }
    if (is_word(word, word_length, "after")) {
        const char* problem = check_after(value);
        return problem != NULL ? problem : copy(value, file->after, sizeof(file->after));
    }
    if (is_word(word, word_length, "user")) {
        return copy(value, file->user, sizeof(file->user));
    }
    if (is_word(word, word_length, "folder")) {
        return value[0] != '/' ? "a folder starts with /" : copy(value, file->folder, sizeof(file->folder));
    }
    if (is_word(word, word_length, "restart")) {
        return read_choice(value, "yes", "no", &file->is_restarted, "restart needs yes or no");
    }
    if (is_word(word, word_length, "start")) {
        return read_choice(value, "boot", "hand", &file->starts_at_boot, "start needs boot or hand");
    }
    return "unknown word";
}

const char* service_file_read(const char* text, size_t size, struct ServiceFile* file, int* line) {
    memset(file, 0, sizeof(*file));
    file->starts_at_boot = true;
    *line = 0;

    for (size_t start = 0; start < size;) {
        char value[SERVICE_LINE_SIZE];
        size_t length = line_length(text, size, start);
        size_t word, word_length, value_start;

        ++*line;
        split(text + start, length, &word, &word_length, &value_start);
        if (word_length > 0 && text[start + word] != '#') {
            size_t value_length = length - value_start;

            while (value_length > 0 && is_space(text[start + value_start + value_length - 1])) {
                value_length--;
            }
            if (value_length >= sizeof(value)) {
                return "this is too long";
            }
            memcpy(value, text + start + value_start, value_length);
            value[value_length] = '\0';

            const char* problem = read_line(text + start + word, word_length, value, file);
            if (problem != NULL) {
                return problem;
            }
        }
        start += length + 1;
    }
    *line = 0;
    return file->run[0] == '\0' ? "there is no line with run" : NULL;
}

size_t service_file_set_start(const char* text, size_t size, bool starts_at_boot, char result[SERVICE_FILE_SIZE]) {
    static const char* const lines[2] = { "start hand\n", "start boot\n" };
    const char* line = lines[starts_at_boot];
    size_t used = 0;

    for (size_t start = 0; start < size;) {
        size_t length = line_length(text, size, start);
        size_t word, word_length, value;

        split(text + start, length, &word, &word_length, &value);
        if (!is_word(text + start + word, word_length, "start")) {
            if (used + length + 1 > SERVICE_FILE_SIZE) {
                return 0;
            }
            memcpy(result + used, text + start, length);
            used += length;
            result[used++] = '\n';
        }
        start += length + 1;
    }
    if (used + strlen(line) > SERVICE_FILE_SIZE) {
        return 0;
    }
    memcpy(result + used, line, strlen(line));
    return used + strlen(line);
}
