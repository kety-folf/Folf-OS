#include "boot_state.h"
#include "string.h"

#include <stdbool.h>
#include <stddef.h>

// The file has the format of GRUB's save_env: this line, then one "name=value"
// per line, and # until the end. Ours is one sector, which disks write in one go.
static const char first_line[] = "# GRUB Environment Block\n";

const char* boot_slot_path(char slot) {
    return slot == 'b' ? "/boot/kernel.b" : "/boot/kernel.a";
}

char boot_slot_other(char slot) {
    return slot == 'b' ? 'a' : 'b';
}

// Find the value of a name. Returns its length, or 0.
static size_t find_value(const char text[SECTOR_SIZE], const char* name, const char** value) {
    size_t length = strlen(name);

    for (size_t start = 0; start < SECTOR_SIZE;) {
        size_t end = start;

        while (end < SECTOR_SIZE && text[end] != '\n') {
            end++;
        }
        if (end - start > length && memcmp(text + start, name, length) == 0 && text[start + length] == '=') {
            *value = text + start + length + 1;
            return end - start - length - 1;
        }
        start = end + 1;
    }

    return 0;
}

static char find_slot(const char text[SECTOR_SIZE], const char* name) {
    const char* value;

    return find_value(text, name, &value) == 1 && (*value == 'a' || *value == 'b') ? *value : 0;
}

enum FatResult boot_state_read(struct FatVolume* volume, struct BootState* state) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;
    const char* text = (const char*) data;
    const char* value;

    enum FatResult result = fat_find(volume, BOOT_STATE_PATH, &entry);
    if (result != FAT_OK) {
        return result;
    }
    fat_open(volume, &entry, &file);
    result = entry.size == SECTOR_SIZE ? fat_read(&file, data, &length) : FAT_DAMAGED;
    if (result != FAT_OK) {
        return result;
    }

    memset(state, 0, sizeof(*state));
    state->good = find_slot(text, "good");
    state->try = find_slot(text, "try");
    size_t digits = find_value(text, "new", &value);
    for (size_t i = 0; i < digits && i < 18 && value[i] >= '0' && value[i] <= '9'; i++) {
        state->new_number = state->new_number * 10 + (value[i] - '0');
    }

    return state->good != 0 ? FAT_OK : FAT_DAMAGED;
}

static size_t add_text(char* data, size_t position, const char* text) {
    memcpy(data + position, text, strlen(text));
    return position + strlen(text);
}

enum FatResult boot_state_write(struct FatVolume* volume, const struct BootState* state) {
    char data[SECTOR_SIZE];
    char digits[21];
    size_t first = sizeof(digits) - 1;
    struct FatEntry entry;

    digits[first] = '\0';
    for (uint64_t left = state->new_number; left > 0; left /= 10) {
        digits[--first] = '0' + left % 10;
    }

    memset(data, '#', sizeof(data));
    size_t position = add_text(data, 0, first_line);
    position = add_text(data, position, state->good == 'b' ? "good=b\ntry=" : "good=a\ntry=");
    position = add_text(data, position, state->try == 'a' ? "a" : state->try == 'b' ? "b" : "");
    position = add_text(data, position, "\nnew=");
    position = add_text(data, position, digits + first);
    add_text(data, position, "\n");

    enum FatResult result = fat_find(volume, BOOT_STATE_PATH, &entry);
    if (result == FAT_OK) {
        return fat_rewrite_sector(volume, &entry, (const uint8_t*) data);
    }
    if (result != FAT_NOT_FOUND) {
        return result;
    }

    result = fat_write_whole(volume, BOOT_STATE_PATH, (const uint8_t*) data, sizeof(data));
    if (result == FAT_OK) {
        result = fat_find(volume, BOOT_STATE_PATH, &entry);
    }
    return result == FAT_OK ? fat_set_read_only(volume, &entry, true) : result;
}

enum FatResult boot_slot_clear(struct FatVolume* volume, char slot) {
    struct BootState state;
    struct FatEntry entry;

    // never leave GRUB without a kernel that works
    enum FatResult result = boot_state_read(volume, &state);
    if (result == FAT_OK && state.good == slot) {
        result = FAT_NOT_ALLOWED;
    }
    if (result == FAT_OK && (state.try != 0 || state.new_number != 0)) {
        state.try = 0;
        state.new_number = 0;
        result = boot_state_write(volume, &state);
    }
    if (result != FAT_OK) {
        return result;
    }

    result = fat_find(volume, boot_slot_path(slot), &entry);
    if (result == FAT_NOT_FOUND) {
        return FAT_OK;
    }
    if (result == FAT_OK) {
        result = fat_set_read_only(volume, &entry, false);
    }
    if (result == FAT_OK) {
        entry.is_read_only = false;
        result = fat_remove(volume, &entry);
    }
    return result;
}

enum FatResult boot_slot_try(struct FatVolume* volume, char slot, uint64_t number) {
    struct BootState state;
    struct FatEntry entry;
    enum FatResult result = fat_find(volume, boot_slot_path(slot), &entry);

    if (result == FAT_OK) {
        result = fat_set_read_only(volume, &entry, true);
    }
    if (result == FAT_OK) {
        result = boot_state_read(volume, &state);
    }
    if (result == FAT_OK) {
        state.try = slot;
        state.new_number = number;
        result = boot_state_write(volume, &state);
    }
    return result;
}
