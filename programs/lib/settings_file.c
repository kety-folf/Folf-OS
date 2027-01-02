#include "settings_file.h"
#include "folder.h"

bool settings_open(struct SettingsFile* file) {
    return settings_open_own(file, "settings.txt");
}

bool settings_open_own(struct SettingsFile* file, const char* name) {
    memset(file, 0, sizeof(*file));
    if (!full_path(NULL, file->path) || !folder_go(file->path, name)) {
        return false;
    }
    int number = file_open(file->path);
    if (number < 0) {
        return true;
    }
    int64_t size = file_read(number, file->text, SETTINGS_SIZE - 1);
    file_close(number);
    size = size > 0 ? size : 0;
    for (int64_t i = 0; i < size; i++) {
        if (file->text[i] == '\r' || file->text[i] == '\0') {
            file->text[i] = '\n';
        }
    }
    memset(file->text + size, 0, SETTINGS_SIZE - size);
    return true;
}

// Returns where the value is, or NULL if the line is about something else.
static const char* find_value(const char* line, const char* name) {
    while (*name != '\0' && *line == *name) {
        line++;
        name++;
    }
    return *name == '\0' && *line == ' ' ? line + 1 : NULL;
}

static const char* next_line(const char* line) {
    while (*line != '\0' && *line != '\n') {
        line++;
    }
    return *line == '\n' ? line + 1 : line;
}

bool settings_get(const struct SettingsFile* file, const char* name, char* value, size_t size) {
    for (const char* line = file->text; *line != '\0'; line = next_line(line)) {
        const char* found = find_value(line, name);
        size_t length = 0;

        while (found != NULL && found[length] != '\0' && found[length] != '\n') {
            length++;
        }
        if (length > 0 && length < size) {
            memcpy(value, found, length);
            value[length] = '\0';
            return true;
        }
    }
    return false;
}

void settings_set(struct SettingsFile* file, const char* name, const char* value) {
    size_t length = 0;
    const char* next;

    for (const char* line = file->text; *line != '\0'; line = next) {
        next = next_line(line);
        if (find_value(line, name) == NULL && *line != '\n') {
            size_t line_length = next - line;

            memmove(file->text + length, line, line_length);
            length += line_length;
        }
    }
    if (length > 0 && file->text[length - 1] != '\n' && length + 1 < SETTINGS_SIZE) {
        file->text[length++] = '\n';
    }
    if (value != NULL && length + strlen(name) + strlen(value) + 3 <= SETTINGS_SIZE) {
        memcpy(file->text + length, name, strlen(name));
        length += strlen(name);
        file->text[length++] = ' ';
        memcpy(file->text + length, value, strlen(value));
        length += strlen(value);
        file->text[length++] = '\n';
    }
    memset(file->text + length, 0, SETTINGS_SIZE - length);
}

bool settings_save(const struct SettingsFile* file) {
    size_t length = strlen(file->text);

    file_remove(file->path); // a new file can't have the name of an old one
    int number = file_create(file->path);
    if (number < 0) {
        return false;
    }
    bool is_written = file_write(number, file->text, length) == (int64_t) length;
    return file_close(number) >= 0 && is_written;
}
