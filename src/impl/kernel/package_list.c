#include "package_list.h"
#include "signed_text.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

static bool read_package(struct Text* text, struct Package* package) {
    uint64_t size;

    if (!text_skip(text, "package ") || !text_read_word(text, text_is_name, package->name, sizeof(package->name))
        || !text_skip(text, " ") || !text_read_word(text, text_is_version, package->version, sizeof(package->version))
        || !text_skip(text, " ") || !text_read_number(text, &size)
        || !text_skip(text, " ") || !text_read_hex(text, package->hash, SHA256_SIZE)
        || !text_skip(text, " ") || !text_read_word(text, text_is_description, package->description, sizeof(package->description))
        || !text_skip(text, "\n")) {
        return false;
    }

    package->size = size;
    return size > 0 && size <= MAX_PACKAGE_SIZE;
}

// Read the signed part.
static const char* read_packages(struct Text text, struct PackageList* list) {
    list->count = 0;
    if (!text_skip(&text, "number ") || !text_read_number(&text, &list->number) || !text_skip(&text, "\n")) {
        return TEXT_BAD;
    }

    while (text.position < text.end) {
        struct Package* package = &list->packages[list->count];

        if (list->count == MAX_PACKAGES || !read_package(&text, package) || package_list_find(list, package->name) != NULL) {
            return TEXT_BAD;
        }
        list->count++;
    }

    return NULL;
}

const char* package_list_read(const char* data, uint32_t size, const uint8_t public_key[32], struct PackageList* list) {
    struct Text text;
    const char* problem = text_open_signed(data, size, "folf-packages 1", public_key, &text);

    return problem != NULL ? problem : read_packages(text, list);
}

const struct Package* package_list_find(const struct PackageList* list, const char* name) {
    for (int i = 0; i < list->count; i++) {
        if (strcmp(list->packages[i].name, name) == 0) {
            return &list->packages[i];
        }
    }

    return NULL;
}
