#include "tar.h"
#include "xz.h"

#define AR_HEADER 60
#define BLOCK 512

// ---- The package ----

static size_t read_decimal(const char* text, int length) {
    size_t number = 0;

    for (int i = 0; i < length && text[i] >= '0' && text[i] <= '9'; i++) {
        number = number * 10 + text[i] - '0';
    }
    return number;
}

const char* deb_unpack(const struct Buffer* deb, struct Buffer* tar) {
    static const char damaged[] = "the package is damaged";
    size_t at = 8;

    if (deb->size < at || memcmp(deb->data, "!<arch>\n", at) != 0) {
        return damaged;
    }
    while (at + AR_HEADER <= deb->size) {
        const char* header = deb->data + at;
        const char* data = header + AR_HEADER;
        size_t size = read_decimal(header + 48, 10);

        at += AR_HEADER;
        if (size > deb->size - at) {
            return damaged;
        }
        if (memcmp(header, "data.tar", 8) == 0) {
            if (memcmp(header + 8, ".xz", 3) != 0) {
                return "it is packed in a way that isn't known here";
            }
            tar->size = 0;
            size_t tar_size = xz_size((const uint8_t*) data, size);
            buffer_make_room(tar, tar_size);
            if (tar_size == 0 || !xz_unpack((const uint8_t*) data, size, (uint8_t*) tar->data, tar_size)) {
                return damaged;
            }
            tar->size = tar_size;
            return NULL;
        }
        at += size + size % 2;
    }
    return damaged;
}

// ---- The files ----

static bool read_octal(const char* text, int length, size_t* number) {
    int i = 0;

    *number = 0;
    while (i < length && text[i] == ' ') {
        i++;
    }
    for (; i < length && text[i] != '\0' && text[i] != ' '; i++) {
        if (text[i] < '0' || text[i] > '7') {
            return false;
        }
        *number = *number * 8 + text[i] - '0';
    }
    return true;
}

static bool is_right_header(const uint8_t* header) {
    size_t wanted;
    size_t sum = 0;

    for (int i = 0; i < BLOCK; i++) {
        sum += i >= 148 && i < 156 ? ' ' : header[i];
    }
    return read_octal((const char*) header + 148, 8, &wanted) && sum == wanted;
}

// Put a path together, without "." and "..". It can't get above the top.
static bool add_path(char path[TAR_PATH_SIZE], const char* more) {
    size_t length = strlen(path);

    while (*more != '\0') {
        size_t size = 0;

        while (more[size] != '\0' && more[size] != '/') {
            size++;
        }
        if (size == 2 && more[0] == '.' && more[1] == '.') {
            while (length > 0 && path[--length] != '/') {
            }
        } else if (size > 0 && !(size == 1 && more[0] == '.')) {
            if (length + size + 2 > TAR_PATH_SIZE) {
                return false;
            }
            path[length++] = '/';
            memcpy(path + length, more, size);
            length += size;
        }
        path[length] = '\0';
        more += size;
        while (*more == '/') {
            more++;
        }
    }
    return true;
}

static bool set_target(struct TarItem* item, const char* target, bool is_from_top) {
    item->target[0] = '\0';
    if (!is_from_top && target[0] != '/') {
        if (!add_path(item->target, item->path) || !add_path(item->target, "..")) {
            return false;
        }
    }
    return add_path(item->target, target);
}

int tar_next(const struct Buffer* tar, size_t* position, struct TarItem* item) {
    static char name[TAR_PATH_SIZE + 1], link[TAR_PATH_SIZE + 1]; // long ones come before
    bool has_name = false;
    bool has_link = false;

    while (tar->size - *position >= BLOCK) {
        const char* header = tar->data + *position;
        size_t size;

        if (header[0] == '\0') {
            return 0;
        }
        if (!is_right_header((const uint8_t*) header) || !read_octal(header + 124, 12, &size)) {
            return -1;
        }
        *position += BLOCK;
        if (size > tar->size - *position) {
            return -1;
        }
        const char* data = tar->data + *position;
        size_t used = (size + BLOCK - 1) / BLOCK * BLOCK;
        *position += used < tar->size - *position ? used : tar->size - *position;

        char type = header[156];
        if (type == 'L' || type == 'K') {
            if (size > TAR_PATH_SIZE) {
                return -1;
            }
            char* to = type == 'L' ? name : link;
            memcpy(to, data, size);
            to[size] = '\0';
            *(type == 'L' ? &has_name : &has_link) = true;
            continue;
        }
        if (type == 'x' || type == 'g') {
            return -1; // Debian doesn't use this kind
        }

        item->path[0] = '\0';
        if (!has_name) {
            char part[156] = "";

            if (memcmp(header + 257, "ustar\0", 6) == 0) {
                memcpy(part, header + 345, 155);
            }
            if (!add_path(item->path, part)) {
                return -1;
            }
            memcpy(name, header, 100);
            name[100] = '\0';
        }
        if (!has_link) {
            memcpy(link, header + 157, 100);
            link[100] = '\0';
        }
        if (!add_path(item->path, name)) {
            return -1;
        }
        has_name = false;
        has_link = false;
        item->is_folder = type == '5';
        item->is_link = type == '1' || type == '2';
        item->data = data;
        item->size = size;
        if (item->is_link && !set_target(item, link, type == '1')) {
            return -1;
        }
        if (item->is_folder || item->is_link || type == '0' || type == '\0') {
            return 1;
        }
    }
    return *position == tar->size ? 0 : -1;
}
