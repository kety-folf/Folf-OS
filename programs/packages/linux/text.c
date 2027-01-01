#include "text.h"
#include "files.h"

#define AT_ONCE 65536

bool text_is(struct Text text, const char* other) {
    return strlen(other) == text.size && memcmp(text.at, other, text.size) == 0;
}

bool text_same(struct Text a, struct Text b) {
    return a.size == b.size && memcmp(a.at, b.at, a.size) == 0;
}

struct Text text_trim(struct Text text) {
    while (text.size > 0 && (text.at[0] == ' ' || text.at[0] == '\n')) {
        text.at++;
        text.size--;
    }
    while (text.size > 0 && (text.at[text.size - 1] == ' ' || text.at[text.size - 1] == '\n')) {
        text.size--;
    }
    return text;
}

void print_text(struct Text text) {
    for (size_t i = 0; i < text.size; i++) {
        print_char(text.at[i]);
    }
}

bool text_next(struct Text* rest, char end, struct Text* part) {
    if (rest->size == 0) {
        return false;
    }
    part->at = rest->at;
    part->size = 0;
    while (part->size < rest->size && rest->at[part->size] != end) {
        part->size++;
    }
    size_t used = part->size < rest->size ? part->size + 1 : part->size;
    rest->at += used;
    rest->size -= used;
    return true;
}

static char to_small(char letter) {
    return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
}

bool same_path(const char* a, const char* b) {
    while (*a != '\0' && to_small(*a) == to_small(*b)) {
        a++;
        b++;
    }
    return *a == *b;
}

void* need_memory(size_t size) {
    static char* rest = NULL;
    static size_t rest_size = 0;

    size = (size + 15) & ~15ull;
    if (size > rest_size) {
        size_t more = size > 1 << 20 ? size : 1 << 20;
        char* memory = memory_grow(more);

        if (memory == NULL) {
            print("\nThere isn't enough memory.\n");
            exit(1);
        }
        if (size >= more) {
            return memory;
        }
        rest = memory;
        rest_size = more;
    }
    rest += size;
    rest_size -= size;
    return rest - size;
}

void buffer_make_room(struct Buffer* buffer, size_t room) {
    if (buffer->data != NULL && room <= buffer->room) {
        return;
    }
    if (buffer->room > 0) {
        room += room / 2; // so that this doesn't happen often
    }
    char* data = need_memory(room + 1);
    if (buffer->size > 0) {
        memcpy(data, buffer->data, buffer->size);
    }
    data[buffer->size] = '\0';
    buffer->data = data;
    buffer->room = room;
}

void buffer_add(struct Buffer* buffer, struct Text text) {
    buffer_make_room(buffer, buffer->size + text.size);
    if (text.size > 0) {
        memcpy(buffer->data + buffer->size, text.at, text.size);
    }
    buffer->size += text.size;
    buffer->data[buffer->size] = '\0';
}

void buffer_add_text(struct Buffer* buffer, const char* text) {
    buffer_add(buffer, (struct Text) { text, strlen(text) });
}

int64_t read_file(const char* path, struct Buffer* buffer) {
    int file = file_open(path);
    int64_t size;

    buffer->size = 0;
    if (file < 0) {
        return file;
    }
    do {
        buffer_make_room(buffer, buffer->size + AT_ONCE);
        size = file_read(file, buffer->data + buffer->size, AT_ONCE);
        buffer->size += size > 0 ? size : 0;
    } while (size > 0);
    buffer->data[buffer->size] = '\0';
    file_close(file);
    return size;
}

int64_t write_file(const char* path, const void* data, size_t size) {
    int file = file_create(path);
    size_t done = 0;

    if (file == PROBLEM_EXISTS) {
        int64_t problem = path_remove(path);

        file = problem < 0 ? (int) problem : file_create(path);
    }
    if (file < 0) {
        return file;
    }
    int64_t result = file;
    while (done < size && result >= 0) {
        size_t part = size - done < AT_ONCE ? size - done : AT_ONCE;

        result = file_write(file, (const char*) data + done, part);
        done += part;
    }
    int64_t end = file_close(file);
    return result < 0 ? result : end;
}
