#include "things.h"
#include "../../lib/folder.h"
#include "../../lib/picture.h"
#include "../../lib/wave.h"

// In is_read_only of what the kernel says about a folder
#define FOLDER_LINK 2
#define FOLDER_LINK_TO_FOLDER 4

#define NAMES_SIZE (160 * 1024)

struct Thing things[MOST_THINGS];
int num_things;
bool are_things_missing;
static char names[NAMES_SIZE];
static size_t names_used;

char small_letter(char letter) {
    return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
}

bool same_text(const char* a, const char* b) {
    while (*a != '\0' && small_letter(*a) == small_letter(*b)) {
        a++;
        b++;
    }
    return small_letter(*a) == small_letter(*b);
}

bool is_folder_kind(enum Kind kind) {
    return kind == KIND_FOLDER || kind == KIND_DRIVE;
}

static enum Kind find_kind(const char* name, bool* is_unsure) {
    static const char* const text_ends[] = {
        "txt", "md", "c", "h", "cfg", "conf", "csv", "log", "html", "htm", "css", "js", "json", "py", "lua", "asm", "xml", "ini",
    };
    const char* dot = NULL;

    *is_unsure = false;
    if (picture_is_name(name)) {
        return KIND_PICTURE;
    }
    if (wave_is_name(name)) {
        return KIND_SOUND;
    }
    for (const char* letter = name; *letter != '\0'; letter++) {
        dot = *letter == '.' ? letter : dot;
    }
    if (dot == NULL || same_text(dot, ".sh")) {
        *is_unsure = true;
        return KIND_OTHER;
    }
    for (size_t i = 0; i < sizeof(text_ends) / sizeof(text_ends[0]); i++) {
        if (same_text(dot + 1, text_ends[i])) {
            return KIND_TEXT;
        }
    }
    return KIND_OTHER;
}

enum Kind kind_of_start(const uint8_t* start, int64_t size) {
    if (size >= 4 && (memcmp(start, "\x7F" "ELF", 4) == 0 || memcmp(start, "#!", 2) == 0)) {
        return KIND_PROGRAM;
    }
    for (int64_t i = 0; i < size; i++) {
        if (start[i] < ' ' && start[i] != '\n' && start[i] != '\r' && start[i] != '\t' && start[i] != '\f' && start[i] != 27) {
            return KIND_OTHER;
        }
    }
    return KIND_TEXT;
}

enum Kind things_look(const char* folder, struct Thing* thing) {
    static uint8_t start[START_SIZE];
    char path[PATH_SIZE];

    if (!thing->is_unsure) {
        return thing->kind;
    }
    thing->is_unsure = false;
    memcpy(path, folder, PATH_SIZE);
    int file = folder_go(path, thing->name) ? file_open(path) : -1;
    if (file >= 0) {
        int64_t size = file_read(file, start, sizeof(start));

        file_close(file);
        thing->kind = size > 0 ? kind_of_start(start, size) : KIND_OTHER;
    }
    return thing->kind;
}

static void add(const char* name, struct Thing thing) {
    size_t size = strlen(name) + 1;

    if (num_things == MOST_THINGS || size > NAMES_SIZE - names_used) {
        are_things_missing = true;
        return;
    }
    memcpy(names + names_used, name, size);
    thing.name = names + names_used;
    names_used += size;
    things[num_things++] = thing;
}

static void read_drives() {
    struct DriveDetails drive;

    for (int i = 0; drive_details(i, &drive); i++) {
        add(drive.name, (struct Thing) { .size = drive.megabytes, .kind = KIND_DRIVE });
    }
}

uint64_t things_size(const char* folder, const char* name, uint32_t size) {
    char path[PATH_SIZE];
    int64_t real = size;

    if (size == FILE_IS_BIG && strlen(folder) < PATH_SIZE) {
        memcpy(path, folder, strlen(folder) + 1);
        real = folder_go(path, name) ? file_size(path) : size;
    }
    return real < 0 ? size : (uint64_t) real;
}

int64_t things_read(const char* path) {
    static struct FolderDetails items[FOLDER_AT_ONCE];
    uint32_t next = 0;
    int64_t count;

    num_things = 0;
    names_used = 0;
    are_things_missing = false;
    if (path[0] == '\0') {
        read_drives();
        return 0;
    }
    while ((count = folder_details(path, &next, items)) > 0 && !are_things_missing) {
        for (int i = 0; i < count; i++) {
            struct Thing thing = { .size = items[i].size, .date = items[i].date, .kind = KIND_FOLDER, .is_read_only = items[i].is_read_only & 1, .is_link = items[i].is_read_only & FOLDER_LINK };

            if (!items[i].is_folder && !(items[i].is_read_only & FOLDER_LINK_TO_FOLDER)) {
                thing.kind = find_kind(items[i].name, &thing.is_unsure);
                thing.size = things_size(path, items[i].name, items[i].size);
            }
            add(items[i].name, thing);
        }
    }
    return count < 0 ? count : 0;
}

// Below 0 if a comes before b
static int compare_names(const struct Thing* a, const struct Thing* b) {
    const char* x = a->name;
    const char* y = b->name;

    while (*x != '\0' && small_letter(*x) == small_letter(*y)) {
        x++;
        y++;
    }
    return (uint8_t) small_letter(*x) - (uint8_t) small_letter(*y);
}

static bool is_before(const struct Thing* a, const struct Thing* b, enum Order order, bool is_reversed) {
    uint64_t x = order == ORDER_SIZE ? a->size : a->date;
    uint64_t y = order == ORDER_SIZE ? b->size : b->date;

    if (is_folder_kind(a->kind) != is_folder_kind(b->kind)) {
        return is_folder_kind(a->kind);
    }
    int result = order == ORDER_NAME || x == y ? compare_names(a, b) : x < y ? -1 : 1;
    return is_reversed ? result > 0 : result < 0;
}

// Compare things that are far apart first, and then closer ones. That is much faster than
// only the ones next to each other.
void things_sort(enum Order order, bool is_reversed) {
    for (int step = num_things / 2; step > 0; step = step > 1 && step < 4 ? 1 : step * 5 / 11) {
        for (int i = step; i < num_things; i++) {
            struct Thing thing = things[i];
            int place = i;

            for (; place >= step && is_before(&thing, &things[place - step], order, is_reversed); place -= step) {
                things[place] = things[place - step];
            }
            things[place] = thing;
        }
    }
}

int things_find(const char* name) {
    for (int i = 0; i < num_things; i++) {
        if (same_text(things[i].name, name)) {
            return i;
        }
    }
    return -1;
}

bool is_real_folder(const struct Thing* thing) {
    return thing->kind == KIND_FOLDER && !thing->is_link;
}
