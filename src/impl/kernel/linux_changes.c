#include "linux_calls.h"
#include "fat.h"
#include "memory.h"
#include "string.h"
#include "user_memory.h"

// Tells programs what happens to files and folders that they chose, which Linux calls
// "inotify". fat.c, streams.c and the files of Linux programs say what they do, so this
// also works for changes by our own programs and the command line.

#define MAX_WATCHED 1024 // in one list
#define MAX_CHANGES 4096 // that wait to be read

// What can happen. The first ones are in fat.h.
#define MOVED_AWAY 0x40
#define MOVED_HERE 0x80
#define ITSELF_REMOVED 0x400
#define ITSELF_MOVED 0x800
#define LOST_SOME 0x4000 // too many were waiting
#define WATCH_ENDED 0x8000
#define IS_FOLDER 0x40000000
#define ALL_CHANGES 0xFFF

// Settings of a watch
#define ONLY_FOLDERS 0x1000000
#define KEEP_LINKS 0x2000000
#define NOT_REMOVED 0x4000000
#define ONLY_NEW 0x10000000 // it must not be in the list yet
#define ADD_TO_OLD 0x20000000
#define ONCE 0x80000000
#define ALL_BITS (ALL_CHANGES | LOST_SOME | WATCH_ENDED | 0x2000 | ONLY_FOLDERS | KEEP_LINKS | NOT_REMOVED | ONLY_NEW | ADD_TO_OLD | IS_FOLDER | ONCE)

#define NORMAL_FLAGS 02004000
#define NAME_STEP 16 // names are made longer to a multiple of this

struct Watched {
    struct Watched* next;
    int number;
    uint32_t wanted;
    const struct FatVolume* volume;
    struct FatEntry entry;
};

// As programs get it, with the name after it
struct ChangeHeader {
    int32_t number;
    uint32_t what;
    uint32_t pair; // the same for both halves of a move
    uint32_t name_size;
};

struct Change {
    struct Change* next;
    struct ChangeHeader header;
    char name[];
};

struct LinuxChanges {
    struct LinuxChanges* next; // in the list of all of them
    struct Watched* watched;
    int num_watched;
    int last_number;
    struct Change* first;
    struct Change* last;
    int count;
    uint64_t news;
};

static struct LinuxChanges* first_list = NULL;
static uint32_t last_pair = 0;

// ---- What happened ----

static void add_change(struct LinuxChanges* list, int number, uint32_t what, uint32_t pair, const char* name) {
    size_t length = name != NULL ? strlen(name) : 0;
    uint32_t name_size = name != NULL ? (length / NAME_STEP + 1) * NAME_STEP : 0;
    const struct Change* last = list->last;

    // the same thing again is only told once
    if (last != NULL && what != WATCH_ENDED && last->header.number == number && last->header.what == what
        && last->header.name_size == name_size && (name == NULL || strcmp(last->name, name) == 0)) {
        return;
    }
    if (list->count >= MAX_CHANGES) {
        if (last->header.what == LOST_SOME) {
            return;
        }
        number = -1;
        what = LOST_SOME;
        pair = name_size = length = 0;
    }

    struct Change* change = memory_alloc(sizeof(*change) + name_size);
    if (change == NULL) {
        return;
    }
    change->header = (struct ChangeHeader) { number, what, pair, name_size };
    if (length > 0) {
        memcpy(change->name, name, length);
    }
    *(list->last != NULL ? &list->last->next : &list->first) = change;
    list->last = change;
    list->count++;
    list->news++;
}

static void remove_watched(struct LinuxChanges* list, struct Watched* watched) {
    struct Watched** place = &list->watched;

    while (*place != watched) {
        place = &(*place)->next;
    }
    *place = watched->next;
    list->num_watched--;
    add_change(list, watched->number, WATCH_ENDED, 0, NULL);
    memory_free(watched);
}

static bool is_same(const struct Watched* watched, const struct FatVolume* volume, const struct FatEntry* entry) {
    const struct FatEntry* other = &watched->entry;

    if (watched->volume != volume || other->is_folder != entry->is_folder) {
        return false;
    }
    // a folder can be found in several ways, but always has the same cluster
    return entry->is_folder ? (uint32_t) other->cluster == (uint32_t) entry->cluster && other->number == entry->number : fat_is_same(other, entry);
}

// Tell whoever watches the folder that this is in, and whoever watches this itself.
static void tell_all(const struct FatVolume* volume, const struct FatEntry* entry, uint32_t what, uint32_t pair, bool is_for_folder) {
    bool is_root = entry->is_folder && entry->cluster == 0;

    for (struct LinuxChanges* list = first_list; list != NULL; list = list->next) {
        struct Watched* next;

        for (struct Watched* watched = list->watched; watched != NULL; watched = next) {
            bool is_it = is_for_folder ? !is_root && watched->volume == volume && watched->entry.is_folder && fat_is_in(&watched->entry, entry)
                : is_same(watched, volume, entry);

            next = watched->next;
            if (!is_it || !(watched->wanted & what)) {
                continue;
            }
            bool has_kind = entry->is_folder && !(what & (ITSELF_REMOVED | ITSELF_MOVED));
            add_change(list, watched->number, what | (has_kind ? IS_FOLDER : 0), pair, is_for_folder ? entry->name : NULL);
            if (watched->wanted & ONCE) {
                remove_watched(list, watched);
            }
        }
    }
}

// It is gone, so nobody can watch it any more.
static void end_watches(const struct FatVolume* volume, const struct FatEntry* entry) {
    tell_all(volume, entry, ITSELF_REMOVED, 0, false);
    for (struct LinuxChanges* list = first_list; list != NULL; list = list->next) {
        struct Watched* next;

        for (struct Watched* watched = list->watched; watched != NULL; watched = next) {
            next = watched->next;
            if (is_same(watched, volume, entry)) {
                remove_watched(list, watched);
            }
        }
    }
}

static void move(const struct FatVolume* volume, const struct FatNews* news) {
    last_pair++;
    tell_all(volume, news->entry, MOVED_AWAY, last_pair, true);
    tell_all(volume, news->moved_to, MOVED_HERE, last_pair, true);
    if (news->replaced != NULL) {
        tell_all(volume, news->replaced, FAT_WAS_LABELLED, 0, false);
    }
    tell_all(volume, news->entry, ITSELF_MOVED, 0, false);
    if (news->replaced != NULL) {
        end_watches(volume, news->replaced);
    }
    for (struct LinuxChanges* list = first_list; list != NULL; list = list->next) {
        for (struct Watched* watched = list->watched; watched != NULL; watched = watched->next) {
            if (is_same(watched, volume, news->entry)) {
                watched->entry = *news->moved_to;
            }
        }
    }
}

static void listen(const struct FatVolume* volume, const struct FatNews* news) {
    switch (news->change) {
        case FAT_WAS_MOVED:
            move(volume, news);
            break;
        case FAT_WAS_ADDED:
            tell_all(volume, news->entry, FAT_WAS_ADDED, 0, true);
            break;
        case FAT_WAS_REMOVED:
            if (!news->entry->is_folder) {
                tell_all(volume, news->entry, FAT_WAS_LABELLED, 0, false);
            }
            tell_all(volume, news->entry, FAT_WAS_REMOVED, 0, true);
            end_watches(volume, news->entry);
            break;
        default:
            tell_all(volume, news->entry, news->change, 0, true);
            tell_all(volume, news->entry, news->change, 0, false);
    }
}

// ---- The lists ----

int64_t linux_make_changes(int flags) {
    if (flags & ~NORMAL_FLAGS) {
        return LINUX_BAD_VALUE;
    }

    struct LinuxChanges* list = memory_alloc(sizeof(*list));
    if (list == NULL) {
        return LINUX_NO_MEMORY;
    }
    int64_t number = linux_add_file(LINUX_CHANGES, list, flags);
    if (number < 0) {
        memory_free(list);
        return number;
    }
    list->next = first_list;
    first_list = list;
    fat_use_listener(listen);
    return number;
}

static void remove_change(struct LinuxChanges* list) {
    struct Change* change = list->first;

    list->first = change->next;
    list->last = list->first != NULL ? list->last : NULL;
    list->count--;
    memory_free(change);
}

void linux_end_changes(struct LinuxChanges* list) {
    struct LinuxChanges** place = &first_list;

    while (list->watched != NULL) {
        struct Watched* watched = list->watched;

        list->watched = watched->next;
        memory_free(watched);
    }
    while (list->first != NULL) {
        remove_change(list);
    }
    while (*place != list) {
        place = &(*place)->next;
    }
    *place = list->next;
    memory_free(list);
    if (first_list == NULL) {
        fat_use_listener(NULL); // then nobody has to tell
    }
}

static int64_t find_list(uint64_t number, struct LinuxChanges** list) {
    const struct LinuxFile* file = linux_get_file(number);

    if (file == NULL) {
        return LINUX_BAD_FILE;
    }
    *list = file->changes;
    return file->kind == LINUX_CHANGES ? 0 : LINUX_BAD_VALUE;
}

int64_t linux_watch_path(uint64_t number, uint64_t path, uint32_t wanted) {
    struct LinuxChanges* list;
    struct Location location;
    struct FatEntry entry;
    int64_t problem = linux_get_file(number) == NULL ? LINUX_BAD_FILE : 0;

    if (!(wanted & ALL_BITS)) {
        return LINUX_BAD_VALUE;
    }
    if (problem == 0 && (wanted & ADD_TO_OLD) && (wanted & ONLY_NEW)) {
        return LINUX_BAD_VALUE;
    }
    if (problem == 0) {
        problem = find_list(number, &list);
    }
    if (problem == 0) {
        problem = linux_find_path(LINUX_CURRENT_FOLDER, path, &location);
    }
    if (problem == 0) {
        problem = linux_find_entry(&location, &entry);
    }
    if (problem == 0 && (wanted & ONLY_FOLDERS) && !entry.is_folder) {
        problem = LINUX_NOT_A_FOLDER;
    }
    if (problem != 0) {
        return problem;
    }

    uint32_t kept = wanted & (ALL_CHANGES | ONCE);
    for (struct Watched* watched = list->watched; watched != NULL; watched = watched->next) {
        if (is_same(watched, &location.drive->volume, &entry)) {
            if (wanted & ONLY_NEW) {
                return LINUX_EXISTS;
            }
            watched->wanted = wanted & ADD_TO_OLD ? watched->wanted | kept : kept;
            return watched->number;
        }
    }

    struct Watched* watched = list->num_watched < MAX_WATCHED ? memory_alloc(sizeof(*watched)) : NULL;
    if (watched == NULL) {
        return list->num_watched < MAX_WATCHED ? LINUX_NO_MEMORY : LINUX_DISK_FULL;
    }
    *watched = (struct Watched) { list->watched, ++list->last_number, kept, &location.drive->volume, entry };
    list->watched = watched;
    list->num_watched++;
    return watched->number;
}

int64_t linux_unwatch(uint64_t number, int watch_number) {
    struct LinuxChanges* list;
    int64_t problem = find_list(number, &list);

    if (problem != 0) {
        return problem;
    }
    for (struct Watched* watched = list->watched; watched != NULL; watched = watched->next) {
        if (watched->number == watch_number) {
            remove_watched(list, watched);
            return 0;
        }
    }
    return LINUX_BAD_VALUE;
}

int64_t linux_read_changes(struct LinuxChanges* list, uint64_t address, uint64_t size) {
    int64_t done = 0;

    if (list->first == NULL) {
        return LINUX_TRY_AGAIN;
    }
    while (list->first != NULL) {
        const struct Change* change = list->first;
        uint64_t needed = sizeof(change->header) + change->header.name_size;

        if (needed > size - done) {
            return done > 0 ? done : LINUX_BAD_VALUE;
        }
        memcpy((void*) (address + done), &change->header, sizeof(change->header));
        memcpy((void*) (address + done + sizeof(change->header)), change->name, change->header.name_size);
        done += needed;
        remove_change(list);
    }
    return done;
}

bool linux_has_changes(const struct LinuxChanges* list) {
    return list->first != NULL;
}

uint64_t linux_changes_news(const struct LinuxChanges* list) {
    return list->news;
}

uint32_t linux_changes_size(const struct LinuxChanges* list) {
    uint32_t size = 0;

    for (const struct Change* change = list->first; change != NULL; change = change->next) {
        size += sizeof(change->header) + change->header.name_size;
    }
    return size;
}
