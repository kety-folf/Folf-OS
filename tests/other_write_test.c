// Tests for changing drives with the file systems of Linux. Makes random changes, and compares
// the drive with a copy of everything in memory. Also turns the power off in the middle.
//
//   other_write_test                                the small ones in drives/, or one with its name
//   other_write_test <image> <seed> <steps> <list>  another one, which really changes. Writes a
//                                                   list of what must be there, for Linux to check
//   ... <second list>                               and turn the power off at the end

#include "other_files.h"
#include "fat_parts.h"
#include "file_date.h"
#include "drive_image.h"
#include "../src/impl/kernel/btrfs_parts.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>

// string.h is the one of Folf-OS
char* strcpy(char* to, const char* from);
char* strcat(char* to, const char* from);
char* strrchr(const char* text, int character);
int strncmp(const char* a, const char* b, size_t length);

static unsigned seed;
static int step;
static enum FatResult last_result;
#define CHECK(condition) do { if (!(condition)) { printf("FAILED: %s (line %d, seed %u, step %d, last result: %s)\n", #condition, __LINE__, seed, step, fat_error(last_result)); fflush(stdout); abort(); } } while (0)

// ---- What the kernel has ----

static long num_allocated = 0;
uint64_t clock_ms() { return 0; }
void* memory_alloc(size_t size) { num_allocated++; return calloc(1, size); }
void memory_free(void* memory) { num_allocated -= memory != NULL; free(memory); }
static uint64_t seconds = 1704067200; // since 1970
static uint32_t date;
static uint32_t get_date() { return date; }

// ---- A drive that can lose its power ----
// What was written since the last flush can be on the drive or not, in any order.

#define MOST_KEPT 200000

static uint8_t* disk;
static uint64_t disk_size;
static long writes_left = -1; // until the power goes off
static bool is_header_whole = false;
static struct { uint64_t sector; uint8_t old[SECTOR_SIZE]; }* kept;
static int num_kept;
static bool is_keeping;
static long num_reads;

static bool read_many(struct BlockDevice* device, uint64_t sector, uint32_t count, void* data) {
    (void) device;
    CHECK(++num_reads < 3000000);
    CHECK(count > 0 && count <= BLOCK_MOST_SECTORS && (sector + count) * SECTOR_SIZE <= disk_size);
    memcpy(data, disk + sector * SECTOR_SIZE, count * SECTOR_SIZE);
    return true;
}

static bool write_many(struct BlockDevice* device, uint64_t sector, uint32_t count, const void* data) {
    (void) device;
    CHECK(count > 0 && count <= BLOCK_MOST_SECTORS && (sector + count) * SECTOR_SIZE <= disk_size);
    for (uint32_t i = 0; i < count; i++) {
        if (writes_left == 0 && !(is_header_whole && sector + i == 3)) { return false; }
        writes_left -= writes_left > 0;
        if (is_keeping) {
            CHECK(num_kept < MOST_KEPT);
            kept[num_kept].sector = sector + i;
            memcpy(kept[num_kept++].old, disk + (sector + i) * SECTOR_SIZE, SECTOR_SIZE);
        }
        memcpy(disk + (sector + i) * SECTOR_SIZE, (const uint8_t*) data + i * SECTOR_SIZE, SECTOR_SIZE);
    }
    return true;
}

static bool read_one(struct BlockDevice* device, uint64_t sector, void* data) { return read_many(device, sector, 1, data); }
static bool write_one(struct BlockDevice* device, uint64_t sector, const void* data) { return write_many(device, sector, 1, data); }
static long num_flushes; // only when something is saved
static bool flush(struct BlockDevice* device) { (void) device; if (writes_left == 0) return false; num_kept = 0; num_flushes++; return true; }

static struct BlockDevice device = { .name = "test", .read = read_one, .read_many = read_many, .write = write_one, .write_many = write_many, .flush = flush };

static void lose_power() {
    // the last ones first, so that the oldest data comes back
    static bool is_lost[MOST_KEPT];

    for (int i = 0; i < num_kept; i++) {
        is_lost[i] = rand() % 2;
        // Linux also needs both halves of its header, and writes them together
        if (is_header_whole && i > 0 && kept[i].sector == 3 && kept[i - 1].sector == 2) { is_lost[i] = is_lost[i - 1]; }
    }
    for (int i = num_kept - 1; i >= 0; i--) {
        if (is_lost[i]) { memcpy(disk + kept[i].sector * SECTOR_SIZE, kept[i].old, SECTOR_SIZE); }
    }
    num_kept = 0;
    writes_left = -1;
}

// ---- What should be there ----

#define MOST_THINGS 12000

struct Thing {
    char path[1200];
    bool is_folder;
    bool is_fixed; // we can't change it
    int file; // others with this number are more names of the same file. 0 for folders
    bool is_ours; // so we know all its names
    bool is_link;
    uint16_t mode;
    uint32_t user, group;
    FatPlace place; // only at the start
    uint64_t size;
    uint8_t* data;
    uint32_t date;
};

static struct Thing* things[MOST_THINGS];
static int num_things;
static FatPlace touched[1000]; // files that were written over. ext4 does that before it saves the rest
static int num_touched;
static struct FatVolume volume;

static void drop(struct Thing* thing) { free(thing->data); free(thing); }

static int last_file;

static void learn_labels(struct Thing* thing, const struct FatEntry* entry) {
    CHECK(entry->has_access || entry->is_folder); // a subvolume that isn't really there
    thing->is_link = entry->is_link;
    thing->mode = entry->mode;
    thing->user = entry->user;
    thing->group = entry->group;
}

static struct Thing* add_thing(const char* path, bool is_folder) {
    struct Thing* thing = calloc(1, sizeof(*thing));

    CHECK(num_things < MOST_THINGS && strlen(path) < sizeof(thing->path));
    strcpy(thing->path, path);
    thing->is_folder = is_folder;
    thing->date = date;
    thing->file = is_folder ? 0 : ++last_file;
    things[num_things++] = thing;
    return thing;
}

static enum FatResult read_file(const struct FatEntry* entry, uint8_t* data) { // room for whole sectors
    struct FatChain chain = fat_chain_start(&volume, entry);
    uint64_t count = (entry->size + SECTOR_SIZE - 1) / SECTOR_SIZE;

    for (uint64_t sector = 0; sector < count;) {
        uint32_t now = 1 + rand() % 200;

        now = count - sector < now ? count - sector : now;
        enum FatResult result = fat_chain_read_many(&chain, sector, now, data + sector * SECTOR_SIZE);
        if (result != FAT_OK) { return result; }
        sector += now;
    }
    return FAT_OK;
}

static uint8_t* make_room(uint64_t size) { return calloc(1, (size + SECTOR_SIZE) / SECTOR_SIZE * SECTOR_SIZE); }

// Everything that the drive had before. Names that we can't show are left out.
static void learn(FatPlace folder, const char* path) {
    struct FatEntry entry;
    uint32_t index = 0;

    while (fat_next_entry(&volume, folder, &index, &entry) == FAT_OK) {
        char inside[1200];

        if (snprintf(inside, sizeof(inside), "%s/%s", path, entry.name) >= 900) { continue; }
        struct FatEntry again;
        if (fat_find(&volume, inside, &again) != FAT_OK || again.number != entry.number || again.first_index != entry.first_index || entry.size > 20000000) { continue; }
        struct Thing* thing = add_thing(inside, entry.is_folder);
        thing->date = entry.changed;
        thing->is_fixed = entry.is_read_only || entry.number == 0;
        thing->size = entry.size;
        thing->place = entry.cluster;
        learn_labels(thing, &entry);
        for (int i = 0; i < num_things - 1 && !entry.is_folder; i++) {
            if (things[i]->place == entry.cluster) { thing->file = things[i]->file; }
        }
        if (entry.is_folder) {
            learn(entry.cluster, inside);
        } else {
            thing->data = make_room(entry.size);
            if (read_file(&entry, thing->data) != FAT_OK) { drop(thing); num_things--; }
        }
    }
}

static bool is_touched(FatPlace place) {
    for (int i = 0; i < num_touched; i++) { if (touched[i] == place) return true; }
    return false;
}

static uint32_t count_names(const struct Thing* thing) {
    uint32_t count = 0;
    for (int i = 0; i < num_things; i++) { count += things[i]->file == thing->file; }
    return count;
}

static bool has_same_labels(const struct Thing* thing, const struct FatEntry* entry) {
    return (entry->has_access || (thing->is_fixed && thing->is_folder)) && entry->is_link == thing->is_link && entry->mode == thing->mode && entry->user == thing->user && entry->group == thing->group
        && (!thing->is_ours || entry->names == count_names(thing));
}

static int compare_all(bool can_differ) { // returns how many are different
    int wrong = 0;

    for (int i = 0; i < num_things; i++) {
        const struct Thing* thing = things[i];
        struct FatEntry entry;
        enum FatResult result = fat_find(&volume, thing->path, &entry);
        bool is_same = result == FAT_OK && entry.is_folder == thing->is_folder && entry.size == thing->size && (thing->is_folder || entry.changed == thing->date) && has_same_labels(thing, &entry);

        if (is_same && !thing->is_folder) {
            uint8_t* data = make_room(thing->size);
            result = read_file(&entry, data);
            is_same = result == FAT_OK && (memcmp(data, thing->data, thing->size) == 0 || is_touched(entry.cluster));
            if (is_same) { memcpy(thing->data, data, thing->size); }
            free(data);
        }
        if (!is_same) {
            wrong++;
            if (!can_differ) {
                printf("FAILED: %s is different: %s, size %llu and not %llu, date %x and not %x, mode %o and not %o, user %u and not %u, %u and not %u names (seed %u, step %d)\n", thing->path, fat_error(result),
                    (unsigned long long) entry.size, (unsigned long long) thing->size, entry.changed, thing->date, entry.mode, thing->mode, entry.user, thing->user, entry.names, count_names(thing), seed, step);
                abort();
            }
        }
    }
    return wrong;
}

static int count_ours(FatPlace folder) { // what is there that we made
    struct FatEntry entry;
    uint32_t index = 0;
    int count = 0;
    enum FatResult result;

    while ((result = fat_next_entry(&volume, folder, &index, &entry)) == FAT_OK) {
        count += strncmp(entry.name, "own", 3) == 0;
        if (entry.is_folder) { count += count_ours(entry.cluster); }
    }
    CHECK(result == FAT_NOT_FOUND);
    return count;
}

static int count_own_things() {
    int count = 0;
    for (int i = 0; i < num_things; i++) { count += strncmp(strrchr(things[i]->path, '/') + 1, "own", 3) == 0; }
    return count;
}

static bool mount() { return other_mount(&volume, &device, 0, disk_size / SECTOR_SIZE); }

// ---- Random changes ----

static int most_bytes = 300000;
static bool can_be_full = false;
static bool is_only_names = false; // a lot of them in one folder
static bool is_writing_over = true;

static bool was_full(enum FatResult result) { last_result = result; return can_be_full && result == FAT_FULL; }
static struct Thing* any_thing() { return num_things > 0 ? things[rand() % num_things] : NULL; }

static uint64_t any_size() {
    if (is_only_names) { return rand() % 50 == 0 ? rand() % 3000 : 0; }
    switch (rand() % 8) {
        case 0: return 0;
        case 1: case 2: return rand() % 3000;
        case 3: case 4: return rand() % 20000;
        case 5: return rand() % 32 * 4096;
        default: return rand() % most_bytes;
    }
}

static void fill(uint8_t* data, uint64_t size) {
    uint32_t value = rand();
    for (uint64_t i = 0; i < size; i++) { value = value * 1103515245 + 12345; data[i] = value >> 16; }
}

static void any_path(char* path) {
    const struct Thing* folder = NULL;
    static int number = 0;

    for (int i = 0; i < 20 && folder == NULL; i++) {
        struct Thing* thing = any_thing();
        if (thing != NULL && thing->is_folder && !thing->is_fixed && strlen(thing->path) < 240) { folder = thing; }
    }
    bool is_index = is_only_names && rand() % 20 != 0;
    sprintf(path, "%s/own%d", is_index ? "/index" : folder != NULL ? folder->path : "", number++);
    for (int i = is_index || rand() % 4 == 0 ? rand() % 200 : rand() % 10; i > 0; i--) { strcat(path, (char[2]) { "abcXYZ:*. -"[rand() % 11], 0 }); }
}

static int find_thing(const char* path) { for (int i = 0; i < num_things; i++) { if (strcmp(things[i]->path, path) == 0) return i; } return -1; }
static bool is_in(const struct Thing* thing, const char* folder) { size_t length = strlen(folder); return strncmp(thing->path, folder, length) == 0 && thing->path[length] == '/'; }

// Something new is there
static struct Thing* add_ours(const char* path, bool is_folder) {
    struct FatEntry entry;
    struct Thing* thing = add_thing(path, is_folder);

    CHECK((last_result = fat_find(&volume, path, &entry)) == FAT_OK && entry.is_folder == is_folder);
    learn_labels(thing, &entry);
    CHECK((thing->mode & 0777) == (thing->is_link ? 0777 : is_folder ? 0755 : 0644) && (is_folder || entry.names == 1));
    thing->is_ours = !is_folder;
    return thing;
}

// After a change, a file doesn't run as another user any more.
static void check_mode(struct Thing* thing) {
    struct FatEntry entry;

    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK);
    CHECK(entry.mode == thing->mode || (!thing->is_folder && entry.mode == (thing->mode & ~06000)));
    thing->mode = entry.mode;
}

// A file changed, so its other names have to change too.
static void tell_names(const struct Thing* from) {
    for (int i = 0; i < num_things; i++) {
        struct Thing* thing = things[i];
        if (thing == from || thing->file == 0 || thing->file != from->file) { continue; }
        thing->size = from->size;
        thing->date = from->date;
        thing->mode = from->mode;
        thing->user = from->user;
        thing->group = from->group;
        free(thing->data);
        thing->data = make_room(from->size);
        memcpy(thing->data, from->data, from->size);
    }
}

static void make_link() {
    char path[1200], target[FAT_NAME_SIZE] = "";
    int length = rand() % 2 ? 1 + rand() % 70 : 1 + rand() % (FAT_NAME_SIZE - 1);

    any_path(path);
    for (int i = 0; i < length; i++) { target[i] = "abcd/."[rand() % 6]; }
    enum FatResult result = fat_make_link(&volume, path, target);
    CHECK(result == FAT_OK || result == FAT_READ_ONLY || was_full(result));
    if (result != FAT_OK) { return; }
    struct Thing* thing = add_ours(path, false);
    CHECK(thing->is_link);
    thing->size = length;
    thing->data = make_room(length);
    memcpy(thing->data, target, length);

    struct FatEntry entry;
    char again[FAT_NAME_SIZE];
    CHECK(fat_find(&volume, path, &entry) == FAT_OK && fat_read_link(&volume, &entry, again) == FAT_OK && strcmp(target, again) == 0);
    CHECK(fat_make_link(&volume, path, target) == FAT_EXISTS);
}

static void add_name() {
    struct Thing* thing = any_thing();
    struct FatEntry entry;
    char path[1200];

    if (thing == NULL || thing->is_fixed) { return; }
    any_path(path);
    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK);
    enum FatResult result = last_result = fat_add_name(&volume, &entry, path);
    if (thing->is_folder) { CHECK(result == FAT_IS_A_FOLDER); return; }
    if (result != FAT_OK) { CHECK(result == FAT_OTHER_PART || result == FAT_READ_ONLY || was_full(result)); return; }
    struct Thing* name = add_thing(path, false);
    name->file = thing->file;
    name->is_ours = thing->is_ours;
    name->is_link = thing->is_link;
    tell_names(thing);
}

static void change_labels() {
    struct Thing* thing = any_thing();
    struct FatEntry entry;
    enum FatResult result;

    if (thing == NULL || thing->is_fixed) { return; }
    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK);
    if (rand() % 2 && !thing->is_link) {
        uint16_t mode = (rand() % 010000) | 0200; // so that we can still change it
        result = fat_set_mode(&volume, &entry, mode);
        if (result == FAT_OK) { thing->mode = mode; }
    } else {
        uint32_t user = rand() % 2 ? 1000u + rand() % 5 : rand() * 2u, group = rand() % 2 ? 0 : rand() * 2u;
        result = fat_set_owner(&volume, &entry, user, group);
        if (result == FAT_OK) { thing->user = user; thing->group = group; }
    }
    CHECK(result == FAT_OK || result == FAT_READ_ONLY || was_full(result));
    check_mode(thing);
    if (!thing->is_folder) { tell_names(thing); }
}

static void create() {
    char path[1200];
    struct FatFile file;
    uint64_t size = any_size(), done = 0;
    uint8_t* data = make_room(size);
    enum FatResult result = FAT_OK;

    any_path(path);
    fill(data, size);
    fat_create(&volume, &file);
    while (done < size && result == FAT_OK) {
        uint64_t now = (1 + rand() % 300) * SECTOR_SIZE;
        now = now < size - done ? now : size - done;
        result = fat_write_many(&file, data + done, now);
        done += now;
    }
    if (result == FAT_OK && rand() % 20 != 0) {
        result = fat_finish(&file, path);
        if (result == FAT_OK) {
            struct Thing* thing = add_ours(path, false);
            thing->size = size;
            thing->data = data;
            return;
        }
    }
    if (result != FAT_OK && result != FAT_READ_ONLY && !was_full(result)) { printf("%zu %s: %s\n", strlen(path), path, fat_error(result)); }
    CHECK(result == FAT_OK || result == FAT_READ_ONLY || was_full(result));
    fat_cancel(&file);
    free(data);
}

static void make_folder() {
    char path[1200];
    any_path(path);
    enum FatResult result = fat_make_folder(&volume, path);
    if (result == FAT_OK) { add_ours(path, true); }
    CHECK(result == FAT_OK || result == FAT_READ_ONLY || was_full(result));
    CHECK(result != FAT_OK || fat_make_folder(&volume, path) == FAT_EXISTS);
}

static void remove_thing() {
    struct Thing* thing = any_thing();
    struct FatEntry entry;
    bool has_more = false;

    if (thing == NULL || thing->is_fixed) { return; }
    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK);
    for (int i = 0; i < num_things; i++) { has_more |= is_in(things[i], thing->path); }
    enum FatResult result = fat_remove(&volume, &entry);
    if (has_more) { CHECK(result == FAT_NOT_EMPTY || result == FAT_NOT_ALLOWED || result == FAT_READ_ONLY || was_full(result)); return; }
    if (result == FAT_OK) {
        int number = find_thing(thing->path);
        result = fat_find(&volume, thing->path, &entry); // maybe there is another that only has other capitals
        CHECK(result == FAT_NOT_FOUND || (result == FAT_OK && strcmp(entry.name, strrchr(thing->path, '/') + 1) != 0));
        drop(thing);
        things[number] = things[--num_things];
        return;
    }
    // it can have things with names that we don't know, or be a subvolume
    if (!was_full(result) && result != FAT_READ_ONLY && !thing->is_folder) { printf("%s: %s\n", thing->path, fat_error(result)); }
    CHECK(was_full(result) || result == FAT_READ_ONLY || (thing->is_folder && strncmp(strrchr(thing->path, '/'), "/own", 4) != 0));
}

static void rename_thing() {
    struct Thing* thing = any_thing();
    struct Thing* other = rand() % 3 == 0 ? any_thing() : NULL;
    struct FatEntry entry, replaced;
    char path[1200];

    if (thing == NULL || thing->is_fixed || (thing->is_folder && strlen(thing->path) > 500)) { return; }
    if (other != NULL && (other->is_folder || other->is_fixed || thing->is_folder || other->file == thing->file)) { return; }
    any_path(path);
    if (other != NULL) { strcpy(path, other->path); }
    if (thing->is_folder && (strlen(path) > 240 || strlen(thing->path) > 240)) { return; }
    if (strrchr(path, '/') - path > 250) { return; } // longer ones aren't allowed
    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK && (other == NULL || fat_find(&volume, other->path, &replaced) == FAT_OK));
    FatPlace old_place = entry.cluster;
    enum FatResult result = fat_rename(&volume, &entry, path, other != NULL ? &replaced : NULL);
    if (result != FAT_OK) {
        CHECK(result == FAT_READ_ONLY || (thing->is_folder && result == FAT_NOT_ALLOWED) || was_full(result));
        return;
    }
    if (other != NULL) {
        struct FatChain chain = fat_chain_start(&volume, &replaced);
        CHECK(fat_chain_free(&chain) == FAT_OK);
        int number = find_thing(path);
        drop(other);
        things[number] = things[--num_things];
    }
    if (entry.cluster != old_place && !thing->is_folder) { // in another subvolume it is another file
        thing->file = ++last_file;
        thing->is_ours = true;
    }
    size_t length = strlen(thing->path);
    char old[1200];
    strcpy(old, thing->path);
    for (int i = 0; i < num_things; i++) {
        if (things[i] == thing || is_in(things[i], old)) {
            char more[1200];
            strcpy(more, things[i]->path + length);
            CHECK(strlen(path) + strlen(more) < sizeof(more));
            strcpy(things[i]->path, path);
            strcat(things[i]->path, more);
        }
    }
    struct FatEntry now;
    CHECK(fat_find(&volume, path, &now) == FAT_OK && fat_is_same(&now, &entry) && now.size == entry.size && now.first_index == entry.first_index);
}

// Like shared_files.c
static void change_file() {
    struct Thing* thing = any_thing();
    struct FatEntry entry;

    if (thing == NULL || thing->is_folder || thing->is_fixed) { return; }
    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK);
    struct FatChain chain = fat_chain_start(&volume, &entry);
    uint64_t size = thing->size;
    if (strcmp(volume.other->name, "ext4") == 0 && is_keeping) {
        CHECK(num_touched < 1000);
        touched[num_touched++] = entry.cluster;
    }
    for (int times = 1 + rand() % 6; times > 0; times--) {
        if (rand() % 5 == 0 && size > 0) {
            size = rand() % 3 == 0 ? 0 : rand() % size;
            enum FatResult result = fat_save_file(&volume, &entry, chain.first_cluster, size);
            if (result == FAT_READ_ONLY) { tell_names(thing); return; } // a link
            if (was_full(result)) { size = thing->size; continue; }
            CHECK(result == FAT_OK && fat_chain_cut(&chain, (size + SECTOR_SIZE - 1) / SECTOR_SIZE) == FAT_OK);
            thing->date = entry.changed;
            thing->size = size;
            memset(thing->data + size, 0, SECTOR_SIZE - size % SECTOR_SIZE);
            continue;
        }
        uint64_t sector = rand() % 3 == 0 ? size / SECTOR_SIZE : rand() % (size / SECTOR_SIZE + 1);
        uint32_t count = rand() % 2 ? 1 : 1 + rand() % 100;
        uint64_t end = (sector + count) * SECTOR_SIZE;
        if (end > 4000000) { continue; }
        if (end > size) { // there are no gaps
            end = size + rand() % (end - size + 1);
            count = (end + SECTOR_SIZE - 1) / SECTOR_SIZE > sector ? (end + SECTOR_SIZE - 1) / SECTOR_SIZE - sector : 0;
            if (count == 0) { continue; }
        } else {
            end = size;
        }
        enum FatResult result = fat_chain_reserve(&chain, sector + count - 1);
        if (result == FAT_READ_ONLY || was_full(result)) { break; }
        CHECK((last_result = result) == FAT_OK);
        uint8_t* data = make_room(end);
        memcpy(data, thing->data, thing->size);
        uint64_t from = sector * SECTOR_SIZE;
        fill(data + from, end < from + count * SECTOR_SIZE ? end - from : count * SECTOR_SIZE);
        result = fat_chain_write_many(&chain, sector, count, data + from);
        CHECK((last_result = result) == FAT_OK);
        free(thing->data);
        thing->data = data;
        thing->size = end;
        size = end;
        if (rand() % 3 == 0) {
            uint8_t back[20 * SECTOR_SIZE];
            uint64_t place = rand() % ((end + SECTOR_SIZE - 1) / SECTOR_SIZE);
            uint64_t all = (end + SECTOR_SIZE - 1) / SECTOR_SIZE - place;
            all = all < 20 ? all : 20;
            CHECK(fat_chain_read_many(&chain, place, all, back) == FAT_OK);
            uint64_t bytes = end - place * SECTOR_SIZE < all * SECTOR_SIZE ? end - place * SECTOR_SIZE : all * SECTOR_SIZE;
            CHECK(memcmp(back, thing->data + place * SECTOR_SIZE, bytes) == 0);
        }
    }
    entry.changed = date;
    enum FatResult result = fat_save_file(&volume, &entry, chain.first_cluster, size);
    CHECK(result == FAT_OK || result == FAT_READ_ONLY);
    if (result == FAT_OK) { thing->date = date; }
    check_mode(thing);
    tell_names(thing);
}

static void change_details() {
    struct Thing* thing = any_thing();
    struct FatEntry entry;

    if (thing == NULL || thing->is_folder || thing->is_fixed) { return; }
    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK);
    enum FatResult result = fat_set_read_only(&volume, &entry, true);
    if (was_full(result) || result == FAT_READ_ONLY) { return; } // a link
    CHECK(result == FAT_OK && fat_find(&volume, thing->path, &entry) == FAT_OK && entry.is_read_only);
    CHECK(fat_remove(&volume, &entry) == FAT_READ_ONLY);
    CHECK(fat_set_read_only(&volume, &entry, false) == FAT_OK);
    uint32_t older = file_date_from_seconds(seconds - 1000);
    if (fat_set_date(&volume, &entry, older) == FAT_OK) { thing->date = older; }
    CHECK(fat_find(&volume, thing->path, &entry) == FAT_OK);
    learn_labels(thing, &entry);
    tell_names(thing);
}

static void change_something() {
    seconds += rand() % 10;
    date = file_date_from_seconds(seconds);
    int what = rand() % 26;
    what = is_only_names && what > 11 && what != 12 ? 0 : what > 15 && what < 20 && !is_writing_over ? 0 : what;
    switch (what) {
        case 0: case 1: case 2: case 3: case 4: case 5: create(); break;
        case 6: case 7: make_folder(); break;
        case 8: case 9: case 10: case 11: remove_thing(); break;
        case 12: case 13: case 14: rename_thing(); break;
        case 15: change_details(); break;
        case 20: case 21: make_link(); break;
        case 22: case 23: add_name(); break;
        case 24: case 25: change_labels(); break;
        default: change_file(); break;
    }
    CHECK(volume.can_write);
}

static void mount_again() {
    other_unmount(&volume);
    CHECK(num_allocated == 0);
    CHECK(mount() && volume.can_write);
    compare_all(false);
}

static void forget_things() { while (num_things > 0) { drop(things[--num_things]); } }

// Change a few things. Then the power goes off while they are saved.
static void test_power() {
    static struct Thing* before[MOST_THINGS];
    int num_before = num_things;
    bool is_sure;

    CHECK(fat_set_clean(&volume));
    for (int i = 0; i < num_things; i++) {
        before[i] = malloc(sizeof(struct Thing));
        *before[i] = *things[i];
        if (things[i]->data != NULL) {
            before[i]->data = make_room(things[i]->size);
            memcpy(before[i]->data, things[i]->data, things[i]->size);
        }
    }
    long flushes = num_flushes;
    num_kept = 0;
    is_keeping = true;
    for (int i = rand() % 6; i >= 0; i--) { change_something(); }
    is_sure = num_flushes == flushes; // or it was saved in between
    writes_left = rand() % 4 == 0 ? rand() % 30 : rand() % 600;
    bool is_saved = fat_set_clean(&volume);
    writes_left = is_saved ? -1 : 0;
    other_unmount(&volume);
    if (!is_saved) { lose_power(); }
    writes_left = -1;
    is_keeping = false;
    num_kept = 0;
    CHECK(mount() && volume.can_write);

    int wrong = compare_all(true) + (count_ours(0) != count_own_things());
    CHECK(!is_saved || wrong == 0);
    if (wrong != 0) { // then it must be as it was before
        forget_things();
        memcpy(things, before, num_before * sizeof(before[0]));
        num_things = num_before;
        if (is_sure) {
            compare_all(false);
            CHECK(count_ours(0) == count_own_things());
        } else {
            forget_things();
            learn(0, "");
        }
    } else {
        for (int i = 0; i < num_before; i++) { drop(before[i]); }
    }
    num_touched = 0;
}

static void test(int steps, int power_every) {
    num_reads = INT64_MIN / 2; // only counts for damaged ones
    date = file_date_from_seconds(seconds);
    fat_use_clock(get_date);
    CHECK(mount());
    CHECK(volume.can_write);
    learn(0, "");
    for (step = 0; step < steps; step++) {
        change_something();
        if (rand() % (is_only_names ? 1500 : 40) == 0) { CHECK(fat_set_clean(&volume)); mount_again(); }
        if (rand() % (is_only_names ? 2000 : 60) == 0) { compare_all(false); }
        if (power_every > 0 && rand() % power_every == 0) { test_power(); }
    }
    CHECK(fat_set_clean(&volume));
    mount_again();
    CHECK(count_ours(0) == count_own_things());
    other_unmount(&volume);
    CHECK(num_allocated == 0);
}

static uint32_t crc32(const uint8_t* data, uint64_t size) {
    uint32_t crc = UINT32_MAX;
    for (uint64_t i = 0; i < size; i++) { crc ^= data[i]; for (int bit = 0; bit < 8; bit++) { crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0); } }
    return ~crc;
}

// ---- Damaged drives ----
// The checksums are right, so nobody notices until the change is halfway. Anything may fail, but
// nothing may crash or go on forever.

static bool is_ext4;
static uint32_t block_size;
static uint8_t is_known[1 << 20]; // blocks that don't just have what is in files

static uint8_t* get_block(uint64_t block) { return block > 0 && block < disk_size / block_size ? disk + block * block_size : NULL; }
static void know(uint64_t block) { if (get_block(block) != NULL) { is_known[block] = 1; } }

static void know_list(uint32_t block, int levels) {
    uint32_t* list = (uint32_t*) get_block(block);
    if (list == NULL) { return; }
    know(block);
    for (uint32_t i = 0; i < block_size / 4 && levels > 1; i++) { know_list(list[i], levels - 1); }
}

static void know_parts(const uint8_t* level, bool is_folder) {
    for (int i = 1; i <= get16(level + 2); i++) {
        const uint8_t* part = level + i * 12;
        if (get16(level + 6) > 0) { know(get32(part + 4)); if (get_block(get32(part + 4)) != NULL) { know_parts(get_block(get32(part + 4)), is_folder); } }
        for (int j = 0; get16(level + 6) == 0 && j < get16(part + 4) && is_folder; j++) { know(get32(part + 8) + j); }
    }
}

// Find names, lists and everything else, on a drive that is fine.
static void know_ext4() {
    const uint8_t* header = disk + 1024;
    block_size = 1024 << get32(header + 24);
    uint32_t group_size = get32(header + 96) & 0x80 ? 64 : 32, per_group = get32(header + 40), inode_size = get16(header + 88);
    memset(is_known, 0, sizeof(is_known));
    for (uint32_t i = 0; i * per_group < get32(header); i++) {
        uint64_t place = (block_size == 1024 ? 2 : 1) * block_size + i * group_size;
        const uint8_t* group = disk + place;
        know(place / block_size); know(get32(group)); know(get32(group + 4));
        for (uint32_t j = 0; j < per_group; j++) {
            uint64_t at = (uint64_t) get32(group + 8) * block_size + j * inode_size;
            const uint8_t* inode = disk + at;
            uint16_t kind = get16(inode) & 0xF000;
            if (get16(inode + 26) == 0 || (kind != 0x4000 && kind != 0x8000)) { continue; }
            know(at / block_size); know(get32(inode + 104));
            if (get32(inode + 32) & 0x80000) { know_parts(inode + 40, kind == 0x4000); continue; }
            for (int k = 0; k < 15; k++) { if (k >= 12) { know_list(get32(inode + 40 + k * 4), k - 11); } else if (kind == 0x4000) { know(get32(inode + 40 + k * 4)); } }
        }
    }
}

static void damage_ext4(int how_often) {
    uint32_t inode_size = get16(disk + 1024 + 88);

    for (uint64_t i = 0; i < disk_size / block_size; i++) {
        uint8_t* block = disk + i * block_size;
        if (!is_known[i] || rand() % how_often != 0) { continue; }
        for (int j = rand() % 4; j >= 0; j--) {
            uint32_t place = rand() % block_size;
            if (rand() % 2) { place = place / inode_size * inode_size + rand() % 60; } // where inodes and lists start
            block[place] = rand() % 2 ? block[place] ^ 1 << rand() % 8 : rand() % 4 == 0 ? 0xFF : rand();
        }
    }
    if (rand() % 10 == 0) { disk[1024 + rand() % 300] = rand(); }
}

static void damage(int how_often) {
    if (is_ext4) { damage_ext4(how_often); return; }
    uint32_t node_size = get32(disk + 65536 + 148);
    int found = 0;

    for (uint64_t place = 1 << 20; place + node_size <= disk_size; place += 4096) {
        uint8_t* node = disk + place;
        uint32_t count = get32(node + 96);

        if (memcmp(node + 32, disk + 65536 + 32, 16) != 0 || get32(node) != ~crc32c(UINT32_MAX, node + 32, node_size - 32)) { continue; }
        if (rand() % how_often != 0) { continue; }
        found++;
        for (int i = rand() % 3; i >= 0; i--) {
            // most often in the list at the start
            uint32_t most = rand() % 3 == 0 || count == 0 ? node_size - 101 : count * 25;
            uint8_t* byte = node + 101 + rand() % (most < node_size - 101 ? most : node_size - 101);
            *byte = rand() % 2 ? *byte ^ 1 << rand() % 8 : rand() % 4 == 0 ? 0xFF : rand();
        }
        if (rand() % 10 == 0) { node[96 + rand() % 5] = rand() % 20; }
        set32(node, ~crc32c(UINT32_MAX, node + 32, node_size - 32));
        for (uint64_t other = place + 4096; other + node_size <= disk_size; other += 4096) { // its copy
            if (memcmp(disk + other + 32, node + 32, 32) == 0 && get64(disk + other + 48) == get64(node + 48)) { memcpy(disk + other, node, node_size); break; }
        }
    }
    (void) found;
}

static void use_damaged(FatPlace folder, int depth, int* left) {
    static uint8_t data[200 * SECTOR_SIZE];
    struct FatEntry entry;
    uint32_t index = 0;

    while (depth < 6 && (*left)-- > 0 && fat_next_entry(&volume, folder, &index, &entry) == FAT_OK) {
        struct FatChain chain = fat_chain_start(&volume, &entry);
        struct FatFile file;
        char path[40];

        if (entry.is_folder) { use_damaged(entry.cluster, depth + 1, left); }
        sprintf(path, "/new%d", rand() % 30);
        switch (rand() % 11) {
            case 7: fat_make_link(&volume, path, rand() % 2 ? "somewhere" : "/a/long/path/that/does/not/fit/in/the/inode/of/ext4/because/it/has/more/than/60"); break;
            case 8: fat_add_name(&volume, &entry, path); break;
            case 9: fat_set_mode(&volume, &entry, rand() % 010000); break;
            case 10: fat_set_owner(&volume, &entry, rand(), rand()); fat_read_link(&volume, &entry, (char[FAT_NAME_SIZE]) { 0 }); break;
            case 0: fat_remove(&volume, &entry); break;
            case 1: fat_rename(&volume, &entry, path, NULL); break;
            case 2: fat_chain_cut(&chain, rand() % 100); break;
            case 3: fat_chain_write_many(&chain, entry.size / SECTOR_SIZE, 1 + rand() % 200, data); break;
            case 4: fat_chain_write(&chain, 0, data); fat_save_file(&volume, &entry, chain.first_cluster, rand() % 5000); break;
            case 5: fat_make_folder(&volume, path); break;
            default:
                fat_create(&volume, &file);
                if (fat_write_many(&file, data, rand() % sizeof(data)) != FAT_OK || fat_finish(&file, path) != FAT_OK) { fat_cancel(&file); }
        }
        if (rand() % 20 == 0) { fat_set_clean(&volume); }
    }
}

static int first_damaged = 1, num_damaged = 60;

static void test_damaged(const uint8_t* good, int from, int count) {
    int num_used = 0, num_kept_on = 0;

    for (int i = from; i < from + count; i++) {
        seed = i;
        srand(seed);
        memcpy(disk, good, disk_size);
        damage(1 + rand() % 12);
        num_reads = 0;
        if (mount()) {
            int left = 150;

            num_used++;
            use_damaged(0, 0, &left);
            fat_set_clean(&volume);
            num_kept_on += volume.can_write;
            other_unmount(&volume);
        }
        CHECK(num_allocated == 0);
    }
    printf("%d of %d damaged ones could be used, and %d were never noticed\n", num_used, count, num_kept_on);
}

static void test_small(const char* name) {
    char path[200];
    uint64_t num_sectors;

    snprintf(path, sizeof(path), "tests/drives/%s.drive", name);
    uint8_t* image = load_drive_image(path, &num_sectors);
    CHECK(image != NULL);
    disk_size = num_sectors * SECTOR_SIZE;
    for (seed = num_damaged > 60 ? 3 : 1; seed <= 3; seed++) {
        disk = malloc(disk_size);
        memcpy(disk, image, disk_size);
        device.num_sectors = disk_size / SECTOR_SIZE;
        srand(seed);
        test(400, 15);
        forget_things();
        if (seed == 3) {
            uint8_t* good = malloc(disk_size);

            memcpy(good, disk, disk_size);
            is_ext4 = strcmp(name, "btrfs") != 0;
            if (is_ext4) { know_ext4(); }
            test_damaged(good, first_damaged, num_damaged);
            free(good);
        }
        free(disk);
    }
    free(image);
    printf("%s: fine\n", name);
}

static void write_list(const char* path) {
    FILE* list = fopen(path, "w");
    for (int i = 0; i < num_things; i++) {
        fprintf(list, "%c %llu %lld %08x %o %u %u %d %s\n", things[i]->is_folder ? 'd' : things[i]->is_link ? 'l' : 'f', (unsigned long long) things[i]->size,
            (long long) file_date_to_seconds(things[i]->date), crc32(things[i]->data, things[i]->size), things[i]->mode, things[i]->user, things[i]->group, things[i]->file, things[i]->path);
    }
    fclose(list);
}

// The power goes off while some changes are saved, and then Linux has to deal with it. Writes
// a second list with what must be there if it was complete.
static void leave_torn(const char* path) {
    CHECK(mount() && volume.can_write);
    is_writing_over = false;
    is_header_whole = true;
    is_keeping = true;
    num_kept = 0;
    long flushes = num_flushes;
    for (int i = 5 + rand() % 20; i >= 0; i--) { change_something(); }
    CHECK(num_flushes == flushes);
    write_list(path);
    writes_left = rand() % 3 == 0 ? rand() % 60 : rand() % 1200;
    bool is_saved = fat_set_clean(&volume);
    writes_left = is_saved ? -1 : 0;
    other_unmount(&volume);
    if (!is_saved) { lose_power(); }
    printf("the power went off %s\n", is_saved ? "after it was saved" : "while it was saved");
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    kept = malloc(MOST_KEPT * sizeof(*kept));
    if (argc >= 5) {
        int image = open(argv[1], O_RDWR);
        struct stat info;

        CHECK(image >= 0 && fstat(image, &info) == 0);
        disk_size = info.st_size;
        disk = mmap(NULL, disk_size, PROT_READ | PROT_WRITE, MAP_SHARED, image, 0);
        CHECK(disk != MAP_FAILED);
        device.num_sectors = disk_size / SECTOR_SIZE;
        seed = atoi(argv[2]);
        srand(seed);
        most_bytes = getenv("MOST") != NULL ? atoi(getenv("MOST")) : most_bytes;
        can_be_full = getenv("FULL") != NULL;
        is_only_names = getenv("NAMES") != NULL;
        test(atoi(argv[3]), getenv("POWER") != NULL ? atoi(getenv("POWER")) : 0);
        write_list(argv[4]);
        if (argc == 6) { leave_torn(argv[5]); }
        CHECK(msync(disk, disk_size, MS_SYNC) == 0);
        printf("seed %u: fine, %d files and folders\n", seed, num_things);
        forget_things();
        return 0;
    }
    if (argc == 3 || argc == 4) { // more damaged ones
        first_damaged = atoi(argv[1]);
        num_damaged = atoi(argv[2]);
    }
    static const char* const names[] = { "btrfs", "ext4-new", "ext4-old", "ext3" };
    const char* only = argc == 2 || argc == 4 ? argv[argc - 1] : NULL;
    for (int i = 0; i < 4; i++) {
        if (only == NULL || strcmp(only, names[i]) == 0) { test_small(names[i]); }
    }
    free(kept);
    printf("All tests for changing other file systems passed\n");
    return 0;
}
