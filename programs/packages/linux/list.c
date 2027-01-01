#include "list.h"

#pragma GCC optimize("O2")

#define NUM_CHAINS 65536
#define AT_ONCE 1024

static struct Package* chains[NUM_CHAINS];

// The packages are in parts, because nobody knows how many there will be.
struct Part {
    struct Package packages[AT_ONCE];
    int count;
    struct Part* next;
};
static struct Part* first_part = NULL;
static struct Part* last_part = NULL;

// ---- Versions ----

static bool is_digit(char letter) {
    return letter >= '0' && letter <= '9';
}

// "~" is before everything, even the end. Letters are before other characters.
static int get_order(struct Text text, size_t at) {
    if (at >= text.size || is_digit(text.at[at])) {
        return 0;
    }
    char letter = text.at[at];
    bool is_letter = (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z');
    return letter == '~' ? -1 : is_letter ? letter : (uint8_t) letter + 256;
}

// Compare text and numbers by turns.
static int compare_parts(struct Text a, struct Text b) {
    size_t i = 0;
    size_t j = 0;

    while (i < a.size || j < b.size) {
        while ((i < a.size && !is_digit(a.at[i])) || (j < b.size && !is_digit(b.at[j]))) {
            int difference = get_order(a, i) - get_order(b, j);

            if (difference != 0) {
                return difference;
            }
            i++;
            j++;
        }
        while (i < a.size && a.at[i] == '0') {
            i++;
        }
        while (j < b.size && b.at[j] == '0') {
            j++;
        }
        int difference = 0;
        while (i < a.size && is_digit(a.at[i]) && j < b.size && is_digit(b.at[j])) {
            difference = difference != 0 ? difference : a.at[i] - b.at[j];
            i++;
            j++;
        }
        if (i < a.size && is_digit(a.at[i])) {
            return 1; // a longer number
        }
        if (j < b.size && is_digit(b.at[j])) {
            return -1;
        }
        if (difference != 0) {
            return difference;
        }
    }
    return 0;
}

// A version is "number:text-text". The first and last part can be missing.
static void split_version(struct Text version, struct Text parts[3]) {
    size_t start = 0;
    size_t end = version.size;

    for (size_t i = 0; i < version.size; i++) {
        if (version.at[i] == ':') {
            start = i + 1;
            break;
        }
    }
    for (size_t i = version.size; i > start; i--) {
        if (version.at[i - 1] == '-') {
            end = i - 1;
            break;
        }
    }
    size_t last = end < version.size ? end + 1 : version.size;
    parts[0] = (struct Text) { version.at, start > 0 ? start - 1 : 0 };
    parts[1] = (struct Text) { version.at + start, end - start };
    parts[2] = (struct Text) { version.at + last, version.size - last };
}

int compare_versions(struct Text a, struct Text b) {
    struct Text a_parts[3], b_parts[3];

    split_version(a, a_parts);
    split_version(b, b_parts);
    for (int i = 0; i < 3; i++) {
        int difference = compare_parts(a_parts[i], b_parts[i]);

        if (difference != 0) {
            return difference;
        }
    }
    return 0;
}

// ---- Needs ----

struct Need read_need(struct Text text) {
    struct Need need = { 0 };
    size_t at = 0;

    text = text_trim(text);
    need.name.at = text.at;
    while (at < text.size && text.at[at] != ' ' && text.at[at] != ':' && text.at[at] != '(' && text.at[at] != '[') {
        at++;
    }
    need.name.size = at;
    while (at < text.size && text.at[at] != '(') {
        at++; // like ":any"
    }
    if (at == text.size) {
        return need;
    }

    need.sign.at = text.at + ++at;
    while (at < text.size && (text.at[at] == '<' || text.at[at] == '=' || text.at[at] == '>')) {
        at++;
        need.sign.size++;
    }
    need.version.at = text.at + at;
    while (at < text.size && text.at[at] != ')') {
        at++;
        need.version.size++;
    }
    need.version = text_trim(need.version);
    return need;
}

bool need_allows(const struct Need* need, struct Text version) {
    if (need->sign.size == 0) {
        return true;
    }
    if (version.size == 0) {
        return false;
    }

    int difference = compare_versions(version, need->version);
    switch (need->sign.at[0]) {
        case '<': return text_is(need->sign, "<<") ? difference < 0 : difference <= 0;
        case '>': return text_is(need->sign, ">>") ? difference > 0 : difference >= 0;
        default: return difference == 0;
    }
}

// ---- The list ----

static struct Package** get_chain(struct Text name) {
    uint32_t hash = 2166136261;

    for (size_t i = 0; i < name.size; i++) {
        hash = (hash ^ (uint8_t) name.at[i]) * 16777619;
    }
    return &chains[(hash ^ hash >> 16) % NUM_CHAINS];
}

struct Package* list_find(struct Text name) {
    for (struct Package* package = *get_chain(name); package != NULL; package = package->next) {
        if (text_same(package->name, name)) {
            return package;
        }
    }
    return NULL;
}

static uint64_t read_whole(struct Text text) {
    uint64_t number = 0;

    for (size_t i = 0; i < text.size && is_digit(text.at[i]) && number < UINT32_MAX; i++) {
        number = number * 10 + text.at[i] - '0';
    }
    return number;
}

static void add_package(const struct Package* new) {
    if (new->name.size == 0 || new->version.size == 0 || new->file.size == 0 || new->hash.size != 64) {
        return;
    }

    struct Package* old = list_find(new->name);
    if (old != NULL) {
        if (compare_versions(new->version, old->version) > 0) {
            struct Package* next = old->next;
            *old = *new;
            old->next = next;
        }
        return;
    }

    if (last_part == NULL || last_part->count == AT_ONCE) {
        struct Part* part = need_memory(sizeof(struct Part));

        part->count = 0;
        part->next = NULL;
        *(last_part == NULL ? &first_part : &last_part->next) = part;
        last_part = part;
    }
    struct Package* package = &last_part->packages[last_part->count++];
    struct Package** chain = get_chain(new->name);
    *package = *new;
    package->next = *chain;
    *chain = package;
}

// Each package has lines like "Version: 1.2", and then an empty line.
void list_add(struct Text text, int source) {
    struct Package package = { .source = source };
    struct Text line;

    while (text_next(&text, '\n', &line)) {
        struct Text value = line;
        struct Text name;

        if (line.size == 0) {
            add_package(&package);
            package = (struct Package) { .source = source };
            continue;
        }
        if (line.at[0] == ' ' || !text_next(&value, ':', &name)) {
            continue; // more of the line before, which isn't needed for anything here
        }
        value = text_trim(value);
        switch (name.at[0]) {
            case 'P':
                if (text_is(name, "Package")) {
                    package.name = value;
                } else if (text_is(name, "Pre-Depends")) {
                    package.needs_before = value;
                } else if (text_is(name, "Provides")) {
                    package.gives = value;
                }
                break;
            case 'V':
                if (text_is(name, "Version")) {
                    package.version = value;
                }
                break;
            case 'D':
                if (text_is(name, "Depends")) {
                    package.needs = value;
                }
                break;
            case 'F':
                if (text_is(name, "Filename")) {
                    package.file = value;
                }
                break;
            case 'S':
                if (text_is(name, "Size")) {
                    package.size = read_whole(value);
                } else if (text_is(name, "SHA256")) {
                    package.hash = value;
                }
                break;
            case 'I':
                if (text_is(name, "Installed-Size")) {
                    package.disk_size = read_whole(value) * 1024;
                }
                break;
        }
    }
    add_package(&package);
}

static bool gives(const struct Package* package, struct Text name, struct Text* version) {
    struct Text rest = package->gives;
    struct Text part;

    while (text_next(&rest, ',', &part)) {
        struct Need given = read_need(part);

        if (text_same(given.name, name)) {
            *version = given.version;
            return true;
        }
    }
    return false;
}

struct Package* list_next_giver(struct Package* last, struct Text name, struct Text* version) {
    static struct Part* part; // of the last one
    int number = 0;

    if (last == NULL) {
        part = first_part;
    } else {
        number = last - part->packages + 1;
    }
    for (; part != NULL; part = part->next, number = 0) {
        for (; number < part->count; number++) {
            if (part->packages[number].gives.size > 0 && gives(&part->packages[number], name, version)) {
                return &part->packages[number];
            }
        }
    }
    return NULL;
}
