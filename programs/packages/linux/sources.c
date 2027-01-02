#include "sources.h"
#include "app.h"
#include "installed.h"
#include "trust.h"
#include "words.h"
#include "xz.h"

#define RELEASE_ROOM 1000000
#define LIST_NAME "main/binary-amd64/Packages.xz"
#define ADDRESS_SIZE 1000
#define TRIES 6

// This is Debian 13, its small updates, and its security updates.
static const struct Source {
    const char* name;
    const char* site;
} sources[] = {
    { "trixie", "http://deb.debian.org/debian/" },
    { "trixie-updates", "http://deb.debian.org/debian/" },
    { "trixie-security", "http://security.debian.org/debian-security/" },
};
#define NUM_SOURCES 3

static bool say(const char* name, const char* problem) {
    print(name);
    print(": ");
    print(problem);
    print("\n");
    return false;
}

// Problems that are often gone a moment later. See net_error() and http.c in the kernel.
static bool can_pass(const char* problem) {
    static const char* const problems[] = {
        "no answer", "the connection was lost", "the server stopped halfway", "can't be reached", "nothing is listening there",
        "the network cable is not connected", "the network did not give us an address", "the network card could not send",
        "another window is using the network", "the server answered with error 500", "the server answered with error 502",
        "the server answered with error 503", "the server answered with error 504",
    };

    for (size_t i = 0; i < sizeof(problems) / sizeof(problems[0]); i++) {
        if (strcmp(problem, problems[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool download(const char* address, size_t room, struct Buffer* data) {
    static struct WebAnswer answer;

    data->size = 0;
    buffer_make_room(data, room);
    for (int i = 1; !web_get(address, data->data, room, &answer); i++) {
        if (i == TRIES || !can_pass(answer.problem)) {
            return say(address, answer.problem);
        }
        print("  ");
        print(answer.problem);
        print(". Trying again...\n");
        sleep_ms(i * 2000);
    }
    if (answer.is_cut) {
        return say(address, "it is bigger than it should be");
    }
    data->size = answer.size;
    data->data[data->size] = '\0';
    return true;
}

// Turn "Sat, 21 Nov 2026 09:15:44 UTC" into 20261121091544. 0 if it isn't a date.
static uint64_t read_date(const char* text) {
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    uint64_t numbers[5] = { 0 }; // day, year, hour, minute, second
    uint64_t month = 0;
    int count = 0;

    while (*text != '\0' && count < 5) {
        if (*text >= '0' && *text <= '9') {
            while (*text >= '0' && *text <= '9') {
                numbers[count] = numbers[count] * 10 + *text++ - '0';
            }
            count++;
            continue;
        }
        if (count == 1 && *text != ' ') {
            for (int i = 0; i < 12 && strlen(text) >= 3; i++) {
                month = memcmp(text, months + i * 3, 3) == 0 ? (uint64_t) i + 1 : month;
            }
            text += strlen(text) >= 3 ? 2 : 0;
        }
        text++;
    }
    if (count < 5 || month == 0) {
        return 0;
    }
    return ((((numbers[1] * 100 + month) * 100 + numbers[0]) * 100 + numbers[2]) * 100 + numbers[3]) * 100 + numbers[4];
}

// Check the signed list of lists, and that it is for this source.
static const char* read_release(const struct Source* source, const struct Buffer* data, struct Release* release, uint64_t* date) {
    char value[100];
    const char* problem = trust_read(data->data, data->size, need_memory(data->size + 1), release);

    if (problem != NULL) {
        return problem;
    }
    if (!release_get(release, "Codename", value, sizeof(value)) || strcmp(value, source->name) != 0) {
        return "this is the list of another Debian";
    }
    *date = release_get(release, "Date", value, sizeof(value)) ? read_date(value) : 0;
    return *date == 0 ? "it has no date" : NULL;
}

static void get_file_path(const struct Source* source, const char* end, char path[PATH_SIZE]) {
    path[0] = '\0';
    add_text(path, PATH_SIZE, INSTALLED_FOLDER "/");
    add_text(path, PATH_SIZE, source->name);
    add_text(path, PATH_SIZE, end);
}

static void get_address(const struct Source* source, const char* file, char address[ADDRESS_SIZE]) {
    address[0] = '\0';
    add_text(address, ADDRESS_SIZE, source->site);
    add_text(address, ADDRESS_SIZE, "dists/");
    add_text(address, ADDRESS_SIZE, source->name);
    add_text(address, ADDRESS_SIZE, file);
}

static void add_hash(char address[ADDRESS_SIZE], const uint8_t hash[32]) {
    for (int i = 0; i < 32; i++) {
        char digits[3] = { "0123456789abcdef"[hash[i] >> 4], "0123456789abcdef"[hash[i] & 15], '\0' };
        add_text(address, ADDRESS_SIZE, digits);
    }
}

// Get the packed list, from the disk if it is still the same.
static bool get_list(const struct Source* source, const struct Release* release, struct Buffer* list, bool* is_new) {
    char path[PATH_SIZE], address[ADDRESS_SIZE], text[100] = "";
    uint8_t hash[32];
    uint64_t size;

    if (!release_find(release, LIST_NAME, hash, &size)) {
        return say(source->name, "it has no list of packages");
    }
    get_file_path(source, ".xz", path);
    *is_new = read_file(path, list) < 0 || list->size != size || !trust_check_hash(list->data, size, hash);
    if (!*is_new) {
        return true;
    }

    add_text(text, sizeof(text), "Getting the list of packages (");
    add_size(text, sizeof(text), size);
    add_text(text, sizeof(text), ")\n");
    print(text);
    // the name with the hash stays the same while Debian changes its lists
    get_address(source, "/main/binary-amd64/by-hash/SHA256/", address);
    add_hash(address, hash);
    if (!download(address, size + 1, list)) {
        return false;
    }
    if (list->size != size || !trust_check_hash(list->data, size, hash)) {
        return say(source->name, "the list isn't the one that Debian signed");
    }
    int64_t result = write_file(path, list->data, list->size);
    if (result < 0) {
        print_problem(path, result);
    }
    return result >= 0;
}

static bool load_source(int number) {
    static struct Buffer old, new, list;
    const struct Source* source = &sources[number];
    struct Release release, old_release;
    char path[PATH_SIZE], address[ADDRESS_SIZE];
    uint64_t date, old_date;
    bool is_new;

    get_address(source, "/InRelease", address);
    if (!download(address, RELEASE_ROOM, &new)) {
        return false;
    }
    const char* problem = read_release(source, &new, &release, &date);
    if (problem != NULL) {
        return say(address, problem);
    }

    // someone could send an old one, to hide that a package was fixed
    get_file_path(source, ".sig", path);
    bool has_old = read_file(path, &old) >= 0 && read_release(source, &old, &old_release, &old_date) == NULL;
    if (has_old && old_date > date) {
        return say(address, "this list is older than the last one");
    }

    if (!get_list(source, &release, &list, &is_new)) {
        return false;
    }
    if (!has_old || old_date != date) {
        int64_t result = write_file(path, new.data, new.size);

        if (result < 0) {
            print_problem(path, result);
            return false;
        }
    }

    size_t size = xz_size((const uint8_t*) list.data, list.size);
    char* text = need_memory(size + 1);
    if (size == 0 || !xz_unpack((const uint8_t*) list.data, list.size, (uint8_t*) text, size)) {
        return say(source->name, "the list can't be unpacked");
    }
    list_add((struct Text) { text, size }, number);
    return true;
}

bool sources_load() {
    for (int i = 0; i < NUM_SOURCES; i++) {
        if (!load_source(i)) {
            return false;
        }
    }
    return true;
}

bool sources_get(const struct Package* package, struct Buffer* data) {
    char address[ADDRESS_SIZE] = "";
    uint8_t hash[32];
    size_t length;

    add_text(address, sizeof(address), sources[package->source].site);
    length = strlen(address);
    if (length + package->file.size >= sizeof(address)) {
        return say("the package", "its address is too long");
    }
    memcpy(address + length, package->file.at, package->file.size);
    address[length + package->file.size] = '\0';

    if (!download(address, package->size + 1, data)) {
        return false;
    }
    if (data->size != package->size || !trust_read_hash(package->hash.at, hash) || !trust_check_hash(data->data, data->size, hash)) {
        return say(address, "this isn't the file that Debian signed");
    }
    return true;
}
