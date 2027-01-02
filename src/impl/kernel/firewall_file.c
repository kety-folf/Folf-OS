#include "firewall.h"
#include "string.h"

#include <stddef.h>

#define FILE_SIZE (8 * SECTOR_SIZE)
_Static_assert((FIREWALL_MOST_RULES + 1) * FIREWALL_TEXT_SIZE <= FILE_SIZE, "All rules must fit");

static struct FatVolume* installed_volume = NULL;
static char text[FILE_SIZE];

// ---- Reading ----

static void use_line(const char* line, struct Firewall* firewall) {
    struct FirewallRule rule;

    if (strcmp(line, "firewall on") == 0 || strcmp(line, "firewall off") == 0) {
        firewall->is_on = line[10] == 'n';
    } else if (strcmp(line, "ping on") == 0 || strcmp(line, "ping off") == 0) {
        firewall->answers_ping = line[6] == 'n';
    } else if (firewall->num_rules < FIREWALL_MOST_RULES && firewall_read_rule(line, &rule)) {
        firewall->rules[firewall->num_rules++] = rule;
    }
}

static enum FatResult read_file(const char* path, struct Firewall* firewall) {
    struct FatEntry entry;
    struct FatFile file;
    uint32_t total = 0;
    uint32_t length = 1;
    enum FatResult result = fat_find(installed_volume, path, &entry);

    if (result != FAT_OK || entry.is_folder || entry.size == 0) {
        return result != FAT_OK ? result : FAT_NOT_FOUND;
    }
    fat_open(installed_volume, &entry, &file);
    while (result == FAT_OK && length > 0 && total < FILE_SIZE) {
        result = fat_read(&file, (uint8_t*) text + total, &length);
        total += result == FAT_OK ? length : 0;
    }

    char line[FIREWALL_TEXT_SIZE];
    size_t size = 0;
    for (uint32_t i = 0; i <= total; i++) {
        char letter = i < total ? text[i] : '\n';

        if (letter == '\n') {
            if (size < sizeof(line)) { // a longer one can't be right
                line[size] = '\0';
                use_line(line, firewall);
            }
            size = 0;
        } else if (letter != '\r') {
            if (size < sizeof(line)) {
                line[size] = letter;
            }
            size += size < sizeof(line);
        }
    }
    return result;
}

void firewall_start(struct FatVolume* volume) {
    struct Firewall firewall = { .answers_ping = true };

    installed_volume = volume;
    enum FatResult result = read_file(FIREWALL_PATH, &firewall);
    if (result == FAT_NOT_FOUND) {
        result = read_file(FIREWALL_NEW_PATH, &firewall); // if saving was interrupted
    }
    if (result != FAT_OK && result != FAT_NOT_FOUND) {
        firewall.is_on = true; // it can't be read, so it is better to be careful
    }
    firewall_use(&firewall);
}

// ---- Saving ----

static uint32_t add_line(uint32_t length, const char* line) {
    memcpy(text + length, line, strlen(line));
    length += strlen(line);
    text[length++] = '\n';
    return length;
}

// The old file is there until the new one is complete.
static enum FatResult save(const struct Firewall* firewall) {
    struct FatEntry entry;
    struct FatEntry old;
    uint32_t length = add_line(0, firewall->is_on ? "firewall on" : "firewall off");

    length = add_line(length, firewall->answers_ping ? "ping on" : "ping off");
    for (uint32_t i = 0; i < firewall->num_rules; i++) {
        char line[FIREWALL_TEXT_SIZE];

        firewall_write_rule(&firewall->rules[i], line);
        length = add_line(length, line);
    }

    enum FatResult result = fat_find(installed_volume, FIREWALL_NEW_PATH, &entry);
    if (result == FAT_OK) {
        result = fat_remove(installed_volume, &entry);
    }
    if (result == FAT_OK || result == FAT_NOT_FOUND) {
        result = fat_write_whole(installed_volume, FIREWALL_NEW_PATH, (const uint8_t*) text, length);
    }
    if (result == FAT_OK) {
        result = fat_find(installed_volume, FIREWALL_NEW_PATH, &entry);
    }
    if (result == FAT_OK) {
        bool has_old = fat_find(installed_volume, FIREWALL_PATH, &old) == FAT_OK;
        result = fat_rename(installed_volume, &entry, FIREWALL_PATH, has_old ? &old : NULL);
    }
    return result;
}

enum FatResult firewall_change(const struct Firewall* firewall) {
    enum FatResult result = installed_volume != NULL ? save(firewall) : FAT_OK;

    if (result == FAT_OK) {
        firewall_use(firewall);
    }
    return result;
}
