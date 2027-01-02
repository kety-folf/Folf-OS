#include "drive_check.h"
#include "exfat.h"
#include "exfat_parts.h"
#include "fat_parts.h"
#include "memory.h"
#include "string.h"

#include <stddef.h>

// First we go through all folders and write down which clusters belong to something. Each can
// only belong to one thing. Then we compare that with what the drive says is used.
//
// A repair never guesses. What a file has lost is cut off, and if anything was lost, the space
// that belongs to nothing stays as it is, because it may be just that.

#define STEPS_PER_TURN 512
#define MOST_PIECES 20 // of a long name
#define FIRST_FOLDERS 64

// Where an entry is. The cluster is a run of one, or 0 for the root folder of FAT16.
struct Spot {
    FatPlace cluster;
    uint32_t index;
};

struct Folder {
    FatPlace place;
    uint32_t num_clusters;
    uint32_t parent; // its first cluster, or 0 for the root folder
};

struct Check {
    struct FatVolume* volume;
    bool is_repairing;
    bool (*go_on)();
    struct DriveReport* report;
    uint32_t num_steps;
    uint32_t cluster_size;
    bool is_space_unsure; // something was lost
    bool has_strangers; // other systems can add things that we don't know, which can have space

    // One bit for each cluster: does it belong to something, and does something start there?
    uint8_t* used;
    uint8_t* starts;

    // The folders that we still have to look at
    struct Folder* folders;
    uint32_t num_folders;
    uint32_t room;
};

// A file or folder, with all entries that belong to it
struct Item {
    bool is_folder;
    FatPlace place;
    uint64_t size; // for folders only on exFAT
    uint32_t count;
    struct Spot spots[MOST_PIECES + 1];
    uint8_t data[MOST_PIECES + 1][ENTRY_SIZE];
};

static bool has_bit(const uint8_t* bits, uint32_t cluster) {
    return bits[cluster / 8] & 1 << cluster % 8;
}

static void set_bit(uint8_t* bits, uint32_t cluster) {
    bits[cluster / 8] |= 1 << cluster % 8;
}

// False if someone wants to stop.
static bool take_step(struct Check* check) {
    return ++check->num_steps % STEPS_PER_TURN != 0 || check->go_on();
}

// ---- Clusters ----

enum ChainEnd {
    CHAIN_ENDS,
    CHAIN_GOES_ON, // but that is all we need
    CHAIN_BREAKS, // it leads to a place that is impossible, or belongs to something else
};

struct Chain {
    enum ChainEnd end;
    uint32_t count; // of good clusters
    uint32_t last; // the last of them, or 0
};

// Write down that these clusters are used.
static enum FatResult claim(struct Check* check, FatPlace place, uint32_t most, struct Chain* chain) {
    struct FatVolume* volume = check->volume;

    *chain = (struct Chain) { .end = CHAIN_ENDS };
    while (place != END_OF_CHAIN) {
        uint32_t cluster = first_of(place);

        if (chain->count == most) {
            chain->end = CHAIN_GOES_ON;
            return FAT_OK;
        }
        if (!fat_is_cluster(volume, cluster) || has_bit(check->used, cluster)) {
            chain->end = CHAIN_BREAKS;
            return FAT_OK;
        }
        set_bit(check->used, cluster);
        chain->last = cluster;
        chain->count++;
        if (!fat_get_next(volume, place, &place)) {
            return FAT_DEVICE_ERROR;
        }
        if (!take_step(check)) {
            return FAT_NOT_ALLOWED;
        }
    }
    return FAT_OK;
}

// Make this the last cluster of its chain.
static enum FatResult end_chain(struct Check* check, uint32_t cluster) {
    return fat_change_next(check->volume, cluster, END_OF_CHAIN) && fat_save_table(check->volume) ? FAT_OK : FAT_DEVICE_ERROR;
}

// ---- Entries ----

struct Reader {
    struct Check* check;
    FatPlace cluster; // 0 for the root folder of FAT16
    uint32_t left; // clusters, with this one
    uint32_t index;
    bool is_again; // the last entry comes once more
    uint8_t last[ENTRY_SIZE];
    struct Spot last_spot;
};

static struct Reader start_reading(struct Check* check, const struct Folder* folder) {
    return (struct Reader) { .check = check, .cluster = folder->place, .left = folder->num_clusters };
}

// FAT_NOT_FOUND means the end. Clusters after a broken link are not read.
static enum FatResult read_next(struct Reader* reader, struct Spot* spot, uint8_t* data) {
    struct FatVolume* volume = reader->check->volume;
    uint8_t* found;

    if (!reader->is_again) {
        if (reader->cluster != 0 && reader->index == volume->sectors_per_cluster * ENTRIES_PER_SECTOR) {
            if (reader->left <= 1) {
                return FAT_NOT_FOUND;
            }
            if (!fat_get_next(volume, reader->cluster, &reader->cluster)) {
                return FAT_DEVICE_ERROR;
            }
            reader->left--;
            reader->index = 0;
        }
        reader->last_spot.cluster = reader->cluster != 0 ? make_run(first_of(reader->cluster), 1) : 0;
        reader->last_spot.index = reader->index;

        enum FatResult result = fat_load_entry(volume, reader->last_spot.cluster, reader->index, &found);
        if (result != FAT_OK) {
            return result;
        }
        memcpy(reader->last, found, ENTRY_SIZE);
        reader->index++;
        if (!take_step(reader->check)) {
            return FAT_NOT_ALLOWED;
        }
    }
    reader->is_again = false;
    *spot = reader->last_spot;
    memcpy(data, reader->last, ENTRY_SIZE);
    return FAT_OK;
}

static enum FatResult save_entry(struct Check* check, const struct Spot* spot, const uint8_t* data) {
    uint8_t* old;
    enum FatResult result = fat_load_entry(check->volume, spot->cluster, spot->index, &old);

    if (result == FAT_OK && memcmp(old, data, ENTRY_SIZE) != 0) {
        memcpy(old, data, ENTRY_SIZE);
        result = fat_save_entry(check->volume);
    }
    return result;
}

static enum FatResult save_item(struct Check* check, struct Item* item) {
    enum FatResult result = FAT_OK;

    for (uint32_t i = 0; i < item->count && result == FAT_OK; i++) {
        result = save_entry(check, &item->spots[i], item->data[i]);
    }
    return result;
}

static enum FatResult remove_item(struct Check* check, struct Item* item) {
    if (!check->is_repairing) {
        return FAT_OK;
    }
    for (uint32_t i = 0; i < item->count; i++) {
        item->data[i][0] = check->volume->is_exfat ? item->data[i][0] & ~ENTRY_USED : ENTRY_DELETED;
    }
    return save_item(check, item);
}

// Change where it is and how big, but not in a way that depends on anything else.
static enum FatResult change_item(struct Check* check, struct Item* item, FatPlace place, uint64_t size) {
    uint8_t* data = item->data[item->count - 1]; // with FAT, the last one has everything

    if (!check->is_repairing) {
        return FAT_OK;
    }
    if (!check->volume->is_exfat) {
        set16(data + 26, first_of(place) & 0xFFFF);
        if (check->volume->is_fat32) {
            set16(data + 20, first_of(place) >> 16);
        }
        set32(data + 28, item->is_folder ? 0 : size);
        return save_item(check, item);
    }

    data = item->data[1];
    data[1] = size == 0 ? HAS_PLACE : data[1];
    set32(data + 20, size == 0 ? 0 : first_of(place));
    set64(data + 24, size);
    if (get64(data + 8) > size || item->is_folder) {
        set64(data + 8, size);
    }
    set16(item->data[0] + 2, exfat_checksum(item->data[0], item->count));
    return save_item(check, item);
}

static void read_name(const struct Check* check, const struct Item* item, char* name) {
    memset(name, 0, FAT_NAME_SIZE);
    if (check->volume->is_exfat) {
        for (uint32_t i = 0; i < item->data[1][3] && i / LETTERS_PER_ENTRY + 2 < item->count; i++) {
            uint16_t letter = get16(item->data[2 + i / LETTERS_PER_ENTRY] + 2 + i % LETTERS_PER_ENTRY * 2);

            name[i] = letter >= ' ' && letter < 127 ? (char) letter : '?';
        }
        return;
    }
    for (uint32_t i = 0; i + 1 < item->count; i++) {
        uint8_t number = item->data[i][0] & 0x1F;

        if (number >= 1 && number <= MOST_PIECES) {
            fat_read_long_name_piece(item->data[i], name);
        }
    }
    if (name[0] == '\0') {
        fat_read_short_name(item->data[item->count - 1], name);
    }
}

// Count something that costs someone data, and remember its name.
static void count_loss(struct Check* check, uint32_t* counter, const struct Item* item) {
    struct DriveReport* report = check->report;
    uint32_t number = report->shortened + report->removed + report->left;

    (*counter)++;
    if (number < CHECK_NAMES) {
        char name[FAT_NAME_SIZE];

        read_name(check, item, name);
        memcpy(report->names[number], name, CHECK_NAME_SIZE - 1);
    }
}

// ---- Files and folders ----

static enum FatResult add_folder(struct Check* check, FatPlace place, uint32_t num_clusters, uint32_t parent) {
    if (check->num_folders == check->room) {
        uint32_t room = check->room == 0 ? FIRST_FOLDERS : check->room * 2;
        struct Folder* folders = memory_alloc((uint64_t) room * sizeof(*folders));

        if (folders == NULL) {
            return FAT_FULL;
        }
        if (check->folders != NULL) {
            memcpy(folders, check->folders, check->num_folders * sizeof(*folders));
        }
        memory_free(check->folders);
        check->folders = folders;
        check->room = room;
    }
    check->folders[check->num_folders++] = (struct Folder) { place, num_clusters, parent };
    return FAT_OK;
}

// With FAT, each folder starts with its own place and the one that it is in.
static enum FatResult check_dots(struct Check* check, const struct Item* item, uint32_t parent, bool* is_folder) {
    uint32_t places[2] = { first_of(item->place), parent };
    bool is_wrong = false;

    for (uint32_t i = 0; i < 2; i++) {
        struct Spot spot = { make_run(first_of(item->place), 1), i };
        uint8_t data[ENTRY_SIZE];
        uint8_t* found;
        enum FatResult result = fat_load_entry(check->volume, spot.cluster, i, &found);

        if (result != FAT_OK) {
            return result;
        }
        memcpy(data, found, ENTRY_SIZE);
        *is_folder = memcmp(data, i == 0 ? ".          " : "..         ", 11) == 0 && (data[11] & ATTRIBUTE_FOLDER);
        if (!*is_folder) {
            return FAT_OK;
        }

        uint32_t place = get16(data + 26) | (check->volume->is_fat32 ? (uint32_t) get16(data + 20) << 16 : 0);
        bool is_root = i == 1 && parent == 0 && check->volume->is_fat32 && place == check->volume->root_cluster;
        if (place == places[i] || is_root) {
            continue;
        }
        is_wrong = true;
        if (check->is_repairing) {
            set16(data + 26, places[i] & 0xFFFF);
            if (check->volume->is_fat32) {
                set16(data + 20, places[i] >> 16);
            }
            result = save_entry(check, &spot, data);
            if (result != FAT_OK) {
                return result;
            }
        }
    }
    check->report->mistakes += is_wrong;
    return FAT_OK;
}

static enum FatResult check_folder_item(struct Check* check, struct Item* item, const struct Chain* chain, uint32_t parent) {
    uint64_t size = (uint64_t) chain->count * check->cluster_size;
    enum FatResult result = FAT_OK;
    bool is_folder = true;

    if (chain->count == 0) {
        count_loss(check, &check->report->removed, item);
        check->is_space_unsure |= chain->end == CHAIN_BREAKS;
        return remove_item(check, item);
    }
    if (!check->volume->is_exfat) {
        result = check_dots(check, item, parent, &is_folder);
        if (result == FAT_OK && !is_folder) {
            count_loss(check, &check->report->left, item);
            check->is_space_unsure = true;
            return FAT_OK;
        }
    }
    if (result == FAT_OK && chain->end == CHAIN_BREAKS) {
        count_loss(check, &check->report->shortened, item);
        check->is_space_unsure = true;
        if (check->is_repairing && run_of(item->place) == 0) {
            result = end_chain(check, chain->last);
        }
    } else if (check->volume->is_exfat && size != item->size) {
        check->report->mistakes++;
    }
    if (result == FAT_OK && check->volume->is_exfat && size != item->size) {
        result = change_item(check, item, item->place, size);
    }
    check->report->folders++;
    return result == FAT_OK ? add_folder(check, item->place, chain->count, parent) : result;
}

static enum FatResult check_file_item(struct Check* check, struct Item* item, const struct Chain* chain, uint32_t wanted) {
    enum FatResult result = FAT_OK;

    check->report->files++;
    if (chain->count < wanted) {
        count_loss(check, &check->report->shortened, item);
        check->is_space_unsure = true;
        if (check->is_repairing && chain->end == CHAIN_BREAKS && chain->count > 0 && run_of(item->place) == 0) {
            result = end_chain(check, chain->last);
        }
        return result == FAT_OK ? change_item(check, item, chain->count > 0 ? item->place : 0, (uint64_t) chain->count * check->cluster_size) : result;
    }
    if (chain->end != CHAIN_ENDS) {
        check->report->mistakes++; // it has more than it needs
        return check->is_repairing ? end_chain(check, chain->last) : FAT_OK;
    }
    return FAT_OK;
}

static enum FatResult check_item(struct Check* check, struct Item* item, uint32_t parent) {
    struct FatVolume* volume = check->volume;
    uint64_t wanted = item->size == 0 ? 0 : (item->size - 1) / check->cluster_size + 1;
    bool is_counted = !item->is_folder || run_of(item->place) > 0; // otherwise only the table knows
    struct Chain chain = { .end = CHAIN_BREAKS };
    enum FatResult result = FAT_OK;

    if (!item->is_folder && item->size == 0) {
        check->report->files++;
        if (first_of(item->place) != 0 && !volume->is_exfat) {
            check->report->mistakes++;
            return change_item(check, item, 0, 0);
        }
        return FAT_OK;
    }

    // If the power went off while it got another name, it has both.
    if (fat_is_cluster(volume, first_of(item->place)) && has_bit(check->starts, first_of(item->place))) {
        check->report->mistakes++;
        return remove_item(check, item);
    }

    if (item->is_folder && volume->is_exfat && item->size == 0) {
        chain.end = CHAIN_ENDS; // it was never more than a name
    } else {
        // more than all there are is the same as one too many
        uint32_t most = !is_counted ? volume->num_clusters : wanted > volume->num_clusters ? volume->num_clusters + 1 : wanted;

        result = claim(check, item->place, most, &chain);
        if (chain.count > 0) {
            set_bit(check->starts, first_of(item->place));
        }
        wanted = most;
    }
    if (result != FAT_OK) {
        return result;
    }
    return item->is_folder ? check_folder_item(check, item, &chain, parent) : check_file_item(check, item, &chain, wanted);
}

static enum FatResult check_fat_folder(struct Check* check, const struct Folder* folder) {
    struct Reader reader = start_reading(check, folder);
    struct Item item = { .count = 0 };
    enum FatResult result;

    while ((result = read_next(&reader, &item.spots[item.count], item.data[item.count])) == FAT_OK) {
        const uint8_t* data = item.data[item.count];

        if (data[0] == ENTRY_END) {
            return FAT_OK;
        }
        if (data[0] != ENTRY_DELETED && (data[11] & 0x3F) == ATTRIBUTE_LONG_NAME) {
            item.count = data[0] & 0x40 ? 0 : item.count; // the first piece
            if (data != item.data[item.count]) {
                item.spots[0] = reader.last_spot;
                memcpy(item.data[0], reader.last, ENTRY_SIZE);
            }
            item.count = item.count < MOST_PIECES ? item.count + 1 : 0;
            continue;
        }
        if (data[0] != ENTRY_DELETED && data[0] != '.' && !(data[11] & ATTRIBUTE_LABEL)) {
            item.is_folder = data[11] & ATTRIBUTE_FOLDER;
            item.place = get16(data + 26) | (check->volume->is_fat32 ? (uint32_t) (get16(data + 20) & 0x0FFF) << 16 : 0);
            item.size = item.is_folder ? 0 : get32(data + 28);
            item.count++;
            result = check_item(check, &item, folder->place == check->volume->root_cluster ? 0 : first_of(folder->place));
            if (result != FAT_OK) {
                return result;
            }
        }
        item.count = 0;
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

// Read everything that belongs to a name. False in is_whole if something is missing.
static enum FatResult read_set(struct Reader* reader, struct Item* item, bool* is_whole) {
    uint32_t wanted = item->data[0][1] + 1;

    *is_whole = wanted >= 3 && wanted <= MOST_ENTRIES;
    for (item->count = 1; *is_whole && item->count < wanted; item->count++) {
        enum FatResult result = read_next(reader, &item->spots[item->count], item->data[item->count]);

        if (result != FAT_OK && result != FAT_NOT_FOUND) {
            return result;
        }
        if (result == FAT_NOT_FOUND || (item->data[item->count][0] & ENTRY_PLACE) != ENTRY_PLACE) {
            *is_whole = false;
            reader->is_again = result == FAT_OK; // it is something else
            return FAT_OK;
        }
        reader->check->has_strangers |= item->data[item->count][0] > ENTRY_NAME;
    }
    *is_whole = *is_whole && exfat_is_good_set(item->data[0], item->count);
    return FAT_OK;
}

static enum FatResult check_exfat_file(struct Check* check, struct Reader* reader, struct Item* item, uint32_t parent) {
    bool is_whole;
    enum FatResult result = read_set(reader, item, &is_whole);

    if (result != FAT_OK) {
        return result;
    }
    if (!is_whole) {
        // we don't know where it was
        uint32_t count = item->count;

        item->count = count < 3 ? 1 : count;
        count_loss(check, &check->report->removed, item);
        item->count = count;
        check->is_space_unsure = true;
        return remove_item(check, item);
    }

    const uint8_t* place = item->data[1];
    bool has_run = place[1] & HAS_NO_CHAIN;
    bool is_sum_wrong = get16(item->data[0] + 2) != exfat_checksum(item->data[0], item->count);
    item->is_folder = item->data[0][4] & ATTRIBUTE_FOLDER;
    item->size = get64(place + 24);
    item->place = get32(place + 20);
    if (has_run && item->size > 0) {
        uint64_t count = (item->size - 1) / check->cluster_size + 1;
        uint32_t most = check->volume->num_clusters + 1;

        item->place = make_run(item->place, count < most ? count : most);
    }
    if (is_sum_wrong || get64(place + 8) > item->size) {
        check->report->mistakes++;
        result = change_item(check, item, item->place, item->size);
    }
    return result == FAT_OK ? check_item(check, item, parent) : result;
}

static enum FatResult check_exfat_folder(struct Check* check, const struct Folder* folder) {
    struct Reader reader = start_reading(check, folder);
    struct Item item;
    bool was_lost = false; // the last entry was part of a name that isn't there
    enum FatResult result;

    while ((result = read_next(&reader, &item.spots[0], item.data[0])) == FAT_OK) {
        uint8_t type = item.data[0][0];
        bool is_lost = type == ENTRY_PLACE || type == ENTRY_NAME;

        if (type == ENTRY_END) {
            return FAT_OK;
        }
        if (type == ENTRY_FILE) {
            result = check_exfat_file(check, &reader, &item, first_of(folder->place));
        } else if (is_lost) {
            check->report->mistakes += !was_lost;
            item.count = 1;
            result = remove_item(check, &item);
        } else if (type > ENTRY_NAME) {
            check->has_strangers = true;
        }
        if (result != FAT_OK) {
            return result;
        }
        was_lost = is_lost;
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

// ---- The root folder ----

// exFAT: the list of used clusters, and the one with capital letters. Mounting made sure that the
// first one is good.
static enum FatResult claim_system(struct Check* check, const struct Folder* root) {
    struct Reader reader = start_reading(check, root);
    struct Spot spot;
    uint8_t data[ENTRY_SIZE];
    enum FatResult result;

    while ((result = read_next(&reader, &spot, data)) == FAT_OK && data[0] != ENTRY_END) {
        uint64_t size = get64(data + 24);

        if ((data[0] == ENTRY_BITMAP || data[0] == ENTRY_CAPITALS) && size > 0) {
            uint64_t wanted = (size - 1) / check->cluster_size + 1;
            uint32_t most = wanted > check->volume->num_clusters ? check->volume->num_clusters + 1 : wanted;
            struct Chain chain;

            result = claim(check, get32(data + 20), most, &chain);
            if (result != FAT_OK) {
                return result;
            }
            if (chain.count < most) {
                check->report->left++;
                check->is_space_unsure = true;
            }
        }
    }
    return result == FAT_NOT_FOUND ? FAT_OK : result;
}

static enum FatResult check_root(struct Check* check) {
    struct FatVolume* volume = check->volume;
    struct Chain chain = { .count = 0 };
    enum FatResult result = FAT_OK;

    if (volume->root_entries == 0) {
        result = claim(check, volume->root_cluster, volume->num_clusters, &chain);
        if (result == FAT_OK && chain.end == CHAIN_BREAKS) {
            check->report->shortened++;
            check->is_space_unsure = true;
            result = check->is_repairing ? end_chain(check, chain.last) : FAT_OK;
        }
    }

    struct Folder root = { volume->root_entries == 0 ? volume->root_cluster : 0, chain.count, 0 };
    if (result == FAT_OK && volume->is_exfat) {
        result = claim_system(check, &root);
    }
    return result == FAT_OK ? add_folder(check, root.place, root.num_clusters, 0) : result;
}

static enum FatResult check_folders(struct Check* check) {
    enum FatResult result = check_root(check);

    while (result == FAT_OK && check->num_folders > 0) {
        struct Folder folder = check->folders[--check->num_folders];

        result = check->volume->is_exfat ? check_exfat_folder(check, &folder) : check_fat_folder(check, &folder);
    }
    return result;
}

// ---- Space ----

// Other systems mark places of the disk that don't work.
static bool is_bad(const struct FatVolume* volume, FatPlace next) {
    return next == (volume->is_exfat ? 0xFFFFFFF7 : volume->is_fat32 ? 0x0FFFFFF7 : 0xFFF7);
}

static enum FatResult check_fat_space(struct Check* check) {
    struct FatVolume* volume = check->volume;
    uint32_t per_sector = SECTOR_SIZE / (volume->is_fat32 ? 4 : 2);
    uint32_t end = volume->num_clusters + 2;
    bool is_freeing = check->is_repairing && !check->is_space_unsure;
    bool is_changed = false;

    for (uint32_t cluster = 2; cluster < end; cluster++) {
        FatPlace next;

        if (!fat_get_next(volume, cluster, &next)) {
            return FAT_DEVICE_ERROR;
        }
        if (next != 0 && !is_bad(volume, next) && !has_bit(check->used, cluster)) {
            check->report->lost_space += check->cluster_size;
            if (is_freeing) {
                fat_change_next(volume, cluster, 0);
                is_changed = true;
            }
        }
        if (is_changed && ((cluster + 1) % per_sector == 0 || cluster + 1 == end)) {
            if (!fat_save_table(volume)) {
                return FAT_DEVICE_ERROR;
            }
            is_changed = false;
        }
        if (!take_step(check)) {
            volume->fat_sector = NO_SECTOR; // what wasn't saved doesn't count
            return FAT_NOT_ALLOWED;
        }
    }
    return FAT_OK;
}

enum Use { USE_RIGHT, USE_LOST, USE_MISSING };

static bool compare_use(struct Check* check, uint32_t cluster, enum Use* use) {
    bool is_used;

    if (!exfat_is_used(check->volume, cluster, &is_used)) {
        return false;
    }
    *use = is_used == has_bit(check->used, cluster) ? USE_RIGHT : is_used ? USE_LOST : USE_MISSING;
    if (*use == USE_LOST) {
        FatPlace next;

        if (!fat_get_next(check->volume, cluster, &next)) {
            return false;
        }
        *use = check->has_strangers || is_bad(check->volume, next) ? USE_RIGHT : USE_LOST;
    }
    return true;
}

static enum FatResult check_exfat_space(struct Check* check) {
    uint32_t end = check->volume->num_clusters + 2;
    bool is_missing = false;

    for (uint32_t cluster = 2; cluster < end;) {
        uint32_t first = cluster;
        enum Use use;
        enum Use next;

        // all that are wrong in the same way at once
        if (!compare_use(check, cluster++, &use)) {
            return FAT_DEVICE_ERROR;
        }
        while (use != USE_RIGHT && cluster < end) {
            if (!compare_use(check, cluster, &next)) {
                return FAT_DEVICE_ERROR;
            }
            if (next != use) {
                break;
            }
            cluster++;
        }
        is_missing |= use == USE_MISSING;
        check->report->lost_space += use == USE_LOST ? (uint64_t) (cluster - first) * check->cluster_size : 0;
        if (check->is_repairing && (use == USE_MISSING || (use == USE_LOST && !check->is_space_unsure))
            && !exfat_mark(check->volume, first, cluster - first, use == USE_MISSING)) {
            return FAT_DEVICE_ERROR;
        }
        if (!take_step(check)) {
            return FAT_NOT_ALLOWED;
        }
    }
    check->report->mistakes += is_missing;
    return FAT_OK;
}

// FAT has its table twice. Everyone reads the first one.
static enum FatResult check_copy(struct Check* check) {
    struct FatVolume* volume = check->volume;
    struct BlockDevice* device = volume->device;
    uint64_t size = ((uint64_t) volume->num_clusters + 2) * (volume->is_fat32 ? 4 : 2);
    bool is_different = false;
    uint8_t first[SECTOR_SIZE];
    uint8_t second[SECTOR_SIZE];

    for (uint64_t sector = 0; volume->num_fats > 1 && sector * SECTOR_SIZE < size; sector++) {
        uint64_t place = volume->fat_start + sector;

        if (!device->read(device, place, first) || !device->read(device, place + volume->sectors_per_fat, second)) {
            return FAT_DEVICE_ERROR;
        }
        if (memcmp(first, second, SECTOR_SIZE) != 0) {
            is_different = true;
            if (check->is_repairing && (!fat_set_dirty(volume) || !device->write(device, place + volume->sectors_per_fat, first))) {
                return FAT_DEVICE_ERROR;
            }
        }
        if (!take_step(check)) {
            return FAT_NOT_ALLOWED;
        }
    }
    check->report->mistakes += is_different;
    return FAT_OK;
}

// ---- All of it ----

static enum FatResult run(struct Check* check) {
    struct FatVolume* volume = check->volume;
    enum FatResult result = volume->is_exfat ? FAT_OK : check_copy(check);

    if (result == FAT_OK) {
        result = check_folders(check);
    }
    if (result == FAT_OK) {
        result = volume->is_exfat ? check_exfat_space(check) : check_fat_space(check);
    }
    check->report->is_space_kept = check->is_space_unsure && check->report->lost_space > 0;
    if (result == FAT_OK && !volume->device->flush(volume->device)) {
        result = FAT_DEVICE_ERROR;
    }
    return result;
}

enum FatResult drive_check(struct FatVolume* volume, bool is_repairing, bool (*go_on)(), struct DriveReport* report) {
    struct Check check = {
        .volume = volume, .is_repairing = is_repairing, .go_on = go_on, .report = report,
        .cluster_size = volume->sectors_per_cluster * SECTOR_SIZE,
    };
    uint64_t size = ((uint64_t) volume->num_clusters + 2 + 7) / 8;
    enum FatResult result = FAT_FULL;

    memset(report, 0, sizeof(*report));
    report->was_open = volume->stays_dirty;
    if (volume->other != NULL) {
        return FAT_READ_ONLY;
    }

    check.used = memory_alloc(size);
    check.starts = memory_alloc(size);
    if (check.used != NULL && check.starts != NULL) {
        result = run(&check);
    }
    memory_free(check.used);
    memory_free(check.starts);
    memory_free(check.folders);

    if (result == FAT_OK && report->left == 0 && (is_repairing || !drive_check_found(report))) {
        volume->is_dirty |= volume->stays_dirty;
        volume->stays_dirty = false;
        if (!fat_set_clean(volume) && drive_check_found(report)) {
            result = FAT_DEVICE_ERROR;
        }
    }
    return result;
}

bool drive_check_found(const struct DriveReport* report) {
    return report->mistakes + report->shortened + report->removed + report->left > 0 || report->lost_space > 0;
}
