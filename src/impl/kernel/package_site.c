#include "package_site.h"
#include "http.h"
#include "keyboard.h"
#include "net.h"
#include "package_key.h"
#include "permissions.h"
#include "print.h"
#include "string.h"

#include <stddef.h>

#define SITE_FILE "/pkgsite.txt"
#define SITE_SIZE 200

void package_site_print_problem(const char* name, const char* problem) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_str(name);
    print_str(": ");
    print_str(problem);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

struct Drive* package_site_drive() {
    return permissions_is_portable() ? drives_find("ram") : permissions_installed_drive();
}

bool package_site_read_setting(const char* path, char* text, uint32_t size) {
    struct FatVolume* volume = &package_site_drive()->volume;
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;

    if (fat_find(volume, path, &entry) != FAT_OK || entry.is_folder) {
        return false;
    }
    fat_open(volume, &entry, &file);
    if (fat_read(&file, data, &length) != FAT_OK) {
        return false;
    }

    if (length > size - 1) {
        length = size - 1;
    }
    memcpy(text, data, length);
    text[length] = '\0';
    return true;
}

bool package_site_connect() {
    static const uint8_t no_key[sizeof(package_key)] = { 0 };

    if (memcmp(package_key, no_key, sizeof(no_key)) == 0) {
        package_site_print_problem("Packages", "this Folf-OS was built without a package key (see docs/packages.md)");
        return false;
    }

    keyboard_take_stop_key(); // forget earlier ones
    enum NetResult result = net_connect();
    if (result != NET_OK) {
        print_start_line();
        package_site_print_problem("Network", net_error(result));
    }
    return result == NET_OK;
}

// ---- Downloading ----

static bool should_stop() {
    return keyboard_take_stop_key();
}

static const char* download(const char* folder, const char* name, const char* (*take)(const uint8_t*, uint32_t)) {
    static struct HttpUrl url;
    static char address[SITE_SIZE + 100];
    const struct HttpHandlers handlers = { take, should_stop };
    size_t length = 0;

    if (!package_site_read_setting(SITE_FILE, address, SITE_SIZE)) {
        memcpy(address, PACKAGE_SITE, sizeof(PACKAGE_SITE));
    }
    while (address[length] > ' ') {
        length++;
    }
    if (length > 0 && address[length - 1] != '/') {
        address[length++] = '/';
    }
    memcpy(address + length, folder, strlen(folder));
    length += strlen(folder);
    memcpy(address + length, name, strlen(name) + 1);

    const char* problem = http_read_url(address, &url);
    return problem != NULL ? problem : http_get(&url, &handlers);
}

static char* wanted_text;
static uint32_t text_size;
static uint32_t max_text_size;

static const char* take_text(const uint8_t* data, uint32_t length) {
    if (length > max_text_size - text_size) {
        return "it is too big";
    }
    memcpy(wanted_text + text_size, data, length);
    text_size += length;
    return NULL;
}

const char* package_site_get_text(const char* name, char* text, uint32_t max_size, uint32_t* size) {
    wanted_text = text;
    text_size = 0;
    max_text_size = max_size;

    const char* problem = download("", name, take_text);
    *size = text_size;
    return problem;
}

#define WRONG_FILE "the file is not the one that was signed"
static struct NewFile* new_file;
static uint32_t wanted_size;
static struct Sha256 new_hash;

static const char* take_file(const uint8_t* data, uint32_t length) {
    if (length > wanted_size - new_file->size) {
        return WRONG_FILE;
    }

    sha256_add(&new_hash, data, length);
    enum FatResult result = new_file_add(new_file, data, length);
    return result == FAT_OK ? NULL : fat_error(result);
}

const char* package_site_get_file(const uint8_t hash[SHA256_SIZE], uint32_t size, struct NewFile* file) {
    char name[2 * SHA256_SIZE + 1];
    uint8_t real_hash[SHA256_SIZE];

    for (int i = 0; i < 2 * SHA256_SIZE; i++) {
        name[i] = "0123456789abcdef"[hash[i / 2] >> (i % 2 == 0 ? 4 : 0) & 15];
    }
    name[2 * SHA256_SIZE] = '\0';

    new_file = file;
    wanted_size = size;
    sha256_start(&new_hash);
    const char* problem = download("files/", name, take_file);
    if (problem != NULL) {
        return problem;
    }
    sha256_finish(&new_hash, real_hash);
    return file->size == size && memcmp(real_hash, hash, SHA256_SIZE) == 0 ? NULL : WRONG_FILE;
}

enum FatResult package_site_hash(struct FatVolume* volume, const struct FatEntry* entry, uint8_t hash[SHA256_SIZE]) {
    struct FatFile file;
    struct Sha256 sha;

    sha256_start(&sha);
    fat_open(volume, entry, &file);
    while (1) {
        uint8_t data[SECTOR_SIZE];
        uint32_t length;
        enum FatResult result = fat_read(&file, data, &length);

        if (result != FAT_OK) {
            return result;
        }
        if (length == 0) {
            sha256_finish(&sha, hash);
            return FAT_OK;
        }
        sha256_add(&sha, data, length);
    }
}
