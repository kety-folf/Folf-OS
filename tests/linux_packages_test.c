// Tests for the program that installs packages from Debian. Runs on the build machine: make test
#include "folf.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// Our own string.h hides the system's one
int strncmp(const char* a, const char* b, size_t size);
char* strcpy(char* to, const char* from);
char* strncpy(char* to, const char* from, size_t size);
char* strcat(char* to, const char* from);
char* strncat(char* to, const char* from, size_t size);
char* strstr(const char* text, const char* part);
char* strtok(char* text, const char* ends);

#include "../programs/packages/linux/xz.c"
#undef HALF
#undef TOP
#undef HEADER_SIZE
#define debian_keys real_keys
#include "../programs/packages/linux/debian_keys.h"
#undef debian_keys
#include "linux_packages_key.h" // another key, only for this test
#include "../programs/packages/linux/trust.c"

// From here on, lists don't need a signature, because the test makes its own.
static const char* read_unsigned(const char* data, size_t size, char* room, struct Release* release) {
    memcpy(room, data, size);
    *release = (struct Release) { room, size };
    return NULL;
}
#define trust_read read_unsigned
#include "../programs/packages/linux/text.c"
#undef AT_ONCE
#include "../programs/packages/linux/list.c"
#undef AT_ONCE
#include "../programs/packages/linux/installed.c"
#undef END
#include "../programs/packages/linux/plan.c"
#include "../programs/packages/linux/place.c"
#include "../programs/packages/linux/tar.c"
#undef BLOCK
#include "../programs/packages/linux/sources.c"
#include "../programs/packages/linux/setup.c"
#include "../programs/packages/linux/put.c"
#define main linux_main
#include "../programs/packages/linux.c"
#undef main

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- Instead of the kernel ----

#define ROOT "disk" // in a new folder in /tmp, which is faster

static char printed[100000];
static int changes_left = -1; // then the power goes out

void print(const char* text) { strncat(printed, text, sizeof(printed) - strlen(printed) - 1); }
void print_char(char character) { char text[2] = { character, 0 }; print(text); }
void print_problem(const char* name, int64_t problem) { print(name); print(problem == -11 ? ": not allowed\n" : ": problem\n"); }
void* memory_grow(size_t size) { // remembers everything, because programs never give memory back
    static void** last;
    void** block = calloc(1, size + 16);
    *block = last;
    last = block;
    return block + 2;
}
int64_t read_input(void* data, size_t size) { (void) size; strcpy(data, "y\n"); return 2; }
const char* problem_name(int64_t problem) { return problem == -8 ? "the disk is full" : "a problem"; }

static const char* drive = "hd0";
static uint32_t system_number = SYSTEM_NEEDED;
bool computer_details(struct ComputerDetails* details) { details->version_number = system_number; return system_number > 0; }
bool full_path(const char* path, char full[PATH_SIZE]) { strcpy(full, path ? drive : "hd0"); strcat(full, path ? ":/" : ":/home/me"); return true; }

static void change() {
    if (changes_left == 0) _exit(77);
    if (changes_left > 0) changes_left--;
}

// Big and small letters are the same, like on FAT.
static const char* real_path(const char* path) {
    static char text[2][600];
    static int next;
    next = !next;
    CHECK(path[0] == '/' && strlen(path) < PATH_SIZE && !strstr(path, "..") && !strstr(path, "//"));
    snprintf(text[next], sizeof(text[0]), ROOT "%s", path);
    for (char* c = text[next] + strlen(ROOT); *c; c++) *c = *c >= 'A' && *c <= 'Z' ? *c + 32 : *c;
    return text[next];
}

static int path_kind(const char* path) {
    struct stat info;
    return stat(real_path(path), &info) != 0 ? 0 : S_ISDIR(info.st_mode) ? 2 : 1;
}

static FILE* open_file[9];
static char new_path[9][600];
int file_open(const char* path) {
    int kind = path_kind(path);
    if (kind != 1) return kind == 0 ? -1 : -4;
    for (int i = 1; i < 9; i++) if (!open_file[i]) { open_file[i] = fopen(real_path(path), "rb"); new_path[i][0] = 0; return i; }
    CHECK(!"too many files are open");
}
int file_create(const char* path) {
    if (path_kind(path)) return PROBLEM_EXISTS;
    for (int i = 1; i < 9; i++) if (!open_file[i]) {
        strcpy(new_path[i], real_path(path));
        open_file[i] = fopen(ROOT ".new", "wb"); // it only exists after closing
        return i;
    }
    CHECK(!"too many files are open");
}
int64_t file_read(int file, void* data, size_t size) { return fread(data, 1, size, open_file[file]); }
int64_t file_write(int file, const void* data, size_t size) { return fwrite(data, 1, size, open_file[file]); }
int file_close(int file) {
    fclose(open_file[file]);
    open_file[file] = NULL;
    if (new_path[file][0] == 0) return 0;
    change();
    return rename(ROOT ".new", new_path[file]) == 0 ? 0 : -1;
}
int64_t folder_make(const char* path) { change(); return path_kind(path) ? PROBLEM_EXISTS : mkdir(real_path(path), 0755) == 0 ? 0 : -1; }
int64_t path_rename(const char* from, const char* to) { change(); return path_kind(to) ? PROBLEM_EXISTS : rename(real_path(from), real_path(to)) == 0 ? 0 : -1; }
int64_t path_remove(const char* path) { change(); return !path_kind(path) ? -1 : remove(real_path(path)) == 0 ? 0 : -5; }
int64_t folder_details(const char* path, uint32_t* next, struct FolderDetails items[FOLDER_AT_ONCE]) {
    DIR* folder = opendir(real_path(path));
    int count = 0;
    uint32_t number = 0;
    if (!folder) return -1;
    for (struct dirent* entry; count < 3 && (entry = readdir(folder));) {
        if (entry->d_name[0] == '.' || number++ < *next) continue;
        char full[600];
        snprintf(full, sizeof(full), "%s/%s", path, entry->d_name);
        items[count] = (struct FolderDetails) { .is_folder = path_kind(full) == 2 };
        strcpy(items[count++].name, entry->d_name);
        *next = number;
    }
    closedir(folder);
    return count;
}

static void write_real(const char* path, const char* text) {
    FILE* file = fopen(real_path(path), "wb");
    CHECK(file); fputs(text, file); fclose(file);
}
static bool has(const char* path, const char* text) { // NULL: it isn't there
    static struct Buffer data;
    if (text == NULL) return path_kind(path) == 0;
    return path_kind(path) == 1 && read_file(path, &data) >= 0 && !strcmp(data.data, text);
}

// The only one that it starts here makes lists of file types.
static int program_result;
int program_start(char** words, int count) {
    CHECK(count == 2 && !strcmp(words[0], "/usr/bin/update-mime-database") && !strcmp(words[1], "/usr/share/mime") && path_kind(words[0]) == 1);
    change();
    folder_make("/usr/share/mime/text");
    write_real("/usr/share/mime/text/plain.xml", "made"); write_real("/usr/share/mime/text/html.xml", "made"); write_real("/usr/share/mime/globs", "made");
    change();
    if (program_result == 0) write_real("/usr/share/mime/mime.cache", "made");
    return 5;
}
int program_wait(int number) { CHECK(number == 5); return program_result; }

// ---- A site with packages ----

struct File { char address[300]; struct Buffer data; };
static struct File site[60];
static int num_files;
static bool is_site_broken;

static int num_silent, num_slept, num_asked; // how many times the site doesn't answer
static const char* silence = "no answer";
void sleep_ms(uint64_t time) { CHECK(time <= 20000); num_slept++; }
bool web_get(const char* address, void* data, uint32_t room, struct WebAnswer* answer) {
    memset(answer, 0, sizeof(*answer));
    change();
    num_asked++;
    if (num_silent > 0) { num_silent--; memset(data, 'x', room < 50 ? room : 50); answer->size = 50; strcpy(answer->problem, silence); return false; }
    for (int i = num_files - 1; i >= 0; i--) if (!strcmp(site[i].address, address)) {
        answer->size = site[i].data.size < room ? site[i].data.size : room;
        answer->is_cut = site[i].data.size > room;
        memcpy(data, site[i].data.data, answer->size);
        if (is_site_broken && strstr(address, "/pool/")) ((char*) data)[answer->size / 2] ^= 1;
        return true;
    }
    strcpy(answer->problem, "the server doesn't have that");
    return false;
}
static struct Buffer* put_on_site(const char* address) {
    struct File* file = &site[num_files++];
    strcpy(file->address, address);
    memset(&file->data, 0, sizeof(file->data));
    return &file->data;
}
static void add_data(struct Buffer* to, const void* data, size_t size) { buffer_add(to, (struct Text) { data, size }); }

// An .xz file that isn't really packed
static void add_xz(struct Buffer* to, const char* data, size_t size) {
    static const uint8_t start[] = { 0xFD, '7', 'z', 'X', 'Z', 0, 0, 0, 0, 0, 0, 0, 2, 0, 0x21, 1, 0x16, 0, 0, 0, 0, 0, 0, 0 };
    size_t before = to->size;
    add_data(to, start, 12); add_data(to, start + 12, 12);
    for (size_t at = 0; at < size; at += 60000) {
        size_t part = size - at < 60000 ? size - at : 60000;
        uint8_t header[3] = { at == 0 ? 1 : 2, (part - 1) >> 8, part - 1 };
        add_data(to, header, 3); add_data(to, data + at, part);
    }
    add_data(to, "\0\0\0\0", 1);
    while ((to->size - before) % 4) add_data(to, "\0", 1);
    uint8_t index[20] = { 0, 1, 1 };
    int length = 3;
    for (size_t rest = size; ; rest >>= 7) { index[length++] = (rest & 127) | (rest > 127 ? 128 : 0); if (rest <= 127) break; }
    while (length % 4) length++;
    length += 4;
    uint8_t end[12] = { 0, 0, 0, 0, length / 4 - 1, 0, 0, 0, 0, 0, 'Y', 'Z' };
    add_data(to, index, length); add_data(to, end, 12);
}

static struct Buffer files; // the .tar of the next package
static struct Buffer stanzas; // the list
static void add_tar(const char* path, char type, const char* text, size_t size) {
    char header[512] = { 0 };
    if (strlen(path) > 99) { add_tar("././@LongLink", 'L', path, strlen(path) + 1); }
    strncpy(header, path, 99);
    bool is_link = type == '1' || type == '2';
    if (is_link) { strncpy(header + 157, text, 99); size = 0; }
    sprintf(header + 124, "%011zo", size);
    header[156] = type;
    memcpy(header + 257, "ustar  ", 8);
    memset(header + 148, ' ', 8);
    unsigned sum = 0;
    for (int i = 0; i < 512; i++) sum += (uint8_t) header[i];
    sprintf(header + 148, "%06o", sum);
    add_data(&files, header, 512);
    if (!is_link && size > 0) {
        add_data(&files, text, size);
        memset(header, 0, 512);
        add_data(&files, header, (512 - size % 512) % 512);
    }
}
static void file(const char* path, const char* text) { add_tar(path, '0', text, strlen(text)); }
static void folder(const char* path) { add_tar(path, '5', "", 0); }
static void link_to(const char* path, const char* target) { add_tar(path, '2', target, 0); }

static void package(const char* name, const char* version, const char* more) {
    char text[2000], address[ADDRESS_SIZE];
    uint8_t hash[32];
    static const char zeros[1024];
    add_data(&files, zeros, 1024);
    snprintf(text, sizeof(text), "http://deb.debian.org/debian/pool/%s_%s.deb", name, version);
    struct Buffer* deb = put_on_site(text);
    struct Buffer packed = { 0 };
    add_xz(&packed, files.data, files.size);
    add_data(deb, "!<arch>\n", 8);
    snprintf(text, sizeof(text), "%-16s%-12d%-6d%-6d%-8s%-10d`\n2.0\n%-16s%-12d%-6d%-6d%-8s%-10zu`\n", "debian-binary", 0, 0, 0, "100644", 4, "data.tar.xz", 0, 0, 0, "100644", packed.size);
    add_data(deb, text, strlen(text)); add_data(deb, packed.data, packed.size);
    sha256(deb->data, deb->size, hash);
    address[0] = 0; add_hash(address, hash);
    snprintf(text, sizeof(text), "Package: %s\nVersion: %s\n%sFilename: pool/%s_%s.deb\nSize: %zu\nSHA256: %s\nInstalled-Size: 5\n\n", name, version, more, name, version, deb->size, address);
    buffer_add_text(&stanzas, text);
    files.size = 0;
}
static void publish(const char* day) {
    for (int i = 0; i < NUM_SOURCES; i++) {
        char text[2000], address[ADDRESS_SIZE];
        uint8_t hash[32];
        struct Buffer list = { 0 };
        if (i == 0) add_xz(&list, stanzas.data, stanzas.size); else add_xz(&list, "\n", 1);
        sha256(list.data, list.size, hash);
        get_address(&sources[i], "/main/binary-amd64/by-hash/SHA256/", address);
        add_hash(address, hash);
        *put_on_site(address) = list;
        char digits[ADDRESS_SIZE] = ""; add_hash(digits, hash);
        get_address(&sources[i], "/InRelease", address);
        snprintf(text, sizeof(text), "Codename: %s\nDate: Sat, %s Nov 2026 09:15:44 UTC\nSHA256:\n %s %zu " LIST_NAME "\n", sources[i].name, day, digits, list.size);
        buffer_add_text(put_on_site(address), text);
    }
    stanzas.size = 0;
}

static char big[300001];
static void make_first() {
    num_files = 0;
    folder("./"); folder("./usr/"); folder("./usr/bin/"); file("./usr/bin/app", "app 1"); link_to("./usr/bin/app-again", "app"); link_to("./usr/bin/other", "/etc/alternatives/other");
    folder("./usr/share/"); folder("./usr/share/app/"); file("./usr/share/app/Old.txt", "old"); file("./usr/share/app/OLD.TXT", "second name");
    folder("./usr/share/man/"); file("./usr/share/man/app.1", "manual"); folder("./etc/"); file("./etc/app.conf", "setting 1"); file("./usr/share/app/bad:name", "x");
    folder("./usr/share/app/1.0/"); folder("./usr/share/app/1.0/deep/"); file("./usr/share/app/1.0/deep/x", "deep"); link_to("./usr/share/app/1", "1.0");
    file("./usr/share/app/1.0/a-very-long-name-that-has-more-than-one-hundred-letters-so-that-it-needs-a-special-header-before-it.txt", "long");
    link_to("./usr/share/app/loop", "."); link_to("./usr/lib/x86_64-linux-gnu/libfromother.so", "libb.so.1"); link_to("./usr/share/app/gone", "nothing"); folder("./usr/share/app/empty/");
    link_to("./usr/share/app/top", "../../../../../../../boot/kernel.bin");
    package("app", "1.0-1", "Depends: liba (>= 1), thing | nothing, debconf (>= 9), debconf-3 | dpkg\nPre-Depends: libb:any (= 2)\nDescription: nice\n Package: liba\n");
    folder("./usr/lib/x86_64-linux-gnu/"); file("./usr/lib/x86_64-linux-gnu/liba.so.1.0", "liba 1"); link_to("./usr/lib/x86_64-linux-gnu/liba.so.1", "liba.so.1.0");
    package("liba", "1.0", "Depends: libb (>= 1)\n");
    file("./usr/lib/x86_64-linux-gnu/libb.so.1", "libb 2"); package("libb", "2", "Depends: liba\n"); // needs the one that needs it
    file("./usr/bin/thing", "thing"); package("giver", "1", "Provides: thing\n");
    folder("./usr/lib/"); folder("./usr/lib/big/"); add_tar("./usr/lib/big/big", '0', big, 300000); link_to("./usr/bin/big", "../lib/big/big");
    for (int i = 0; i < 12; i++) { char name[50]; sprintf(name, "./usr/lib/big/big-%d", i); link_to(name, "big"); }
    package("big", "1", "");
    file("./usr/bin/APP", "clash"); package("clash", "1", "Depends: big\n");
    folder("./usr/share/app/"); file("./usr/share/app/oLD.txt", "other"); file("./usr/share/app/own", "own"); link_to("./usr/share/app/1.0/deep/X", "../../own"); package("similar", "1", "");
    folder("./usr/bin/"); file("./usr/bin/less", "less 1"); package("less", "1", "");
    for (int i = 0; i < 4; i++) { static const char* const names[] = { "coreutils", "findutils", "grep", "sed" }; char name[50]; sprintf(name, "./usr/sbin/%s", names[i]); file(name, "small"); package(names[i], "1", ""); }
    file("./usr/bin/git", "git 1"); package("git", "1", "");
    folder("./usr/share/"); folder("./usr/share/mime/"); folder("./usr/share/mime/packages/"); file("./usr/share/mime/packages/types.xml", "types"); package("types", "1", "");
    file("./usr/bin/update-mime-database", "program"); package("mimer", "1", "Depends: types\n");
    folder("./usr/share/mime/packages/"); file("./usr/share/mime/packages/more.xml", "more"); package("typer", "1", "");
    package("needy", "1", "Depends: nowhere (>= 1)\n"); package("picky", "1", "Depends: liba (>= 1.5)\n");
    publish("21");
}
static void make_second() {
    make_first();
    folder("./usr/bin/"); file("./usr/bin/app", "app 2"); link_to("./usr/bin/app-again", "app"); file("./etc/app.conf", "setting 2");
    folder("./usr/share/app/"); file("./usr/share/app/new.txt", "new"); link_to("./usr/lib/x86_64-linux-gnu/libfromother.so", "libb.so.1");
    package("app", "1.0-2", "Depends: liba (= 1.1), thing\nPre-Depends: libb:any (>= 2)\n");
    file("./usr/lib/x86_64-linux-gnu/liba.so.1.1", "liba 1.1"); link_to("./usr/lib/x86_64-linux-gnu/liba.so.1", "liba.so.1.1"); package("liba", "1.1", "Depends: libb\n");
    file("./usr/lib/x86_64-linux-gnu/libb.so.1", "libb 3"); package("libb", "3", "");
    file("./usr/bin/thing", "thing"); package("giver", "1", "Provides: thing\n");
    package("extra", "1", "Depends: liba (>= 1.1)\n");
    publish("22");
}

// ---- Whole commands ----

static void reset() {
    CHECK(system("rm -rf " ROOT " && mkdir -p " ROOT "/programs " ROOT "/usr") == 0);
    write_real("/programs/mine", "mine");
}

// Each command is a new process, like in Folf-OS. Returns what main gave, or 77.
static int run(const char* command, int changes) {
    int ends[2], status;
    CHECK(pipe(ends) == 0);
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        char text[200] = "";
        char* words[10] = { "linux" };
        int count = 1;
        strcpy(text, command);
        for (char* word = strtok(text, " "); word; word = strtok(NULL, " ")) words[count++] = word;
        printed[0] = 0;
        changes_left = changes;
        int code = linux_main(count, words);
        CHECK(write(ends[1], printed, strlen(printed)) == (ssize_t) strlen(printed));
        _exit(code);
    }
    close(ends[1]);
    size_t size = 0;
    for (ssize_t more; (more = read(ends[0], printed + size, sizeof(printed) - 1 - size)) > 0;) size += more;
    printed[size] = 0;
    close(ends[0]);
    CHECK(waitpid(child, &status, 0) == child);
    if (!WIFEXITED(status)) { printf("CRASHED: %s\n%s", command, printed); exit(1); }
    return WEXITSTATUS(status);
}
#define RUN(command, code, text) do { \
    int result = run(command, -1); \
    if (result != (code) || !strstr(printed, text)) { printf("FAILED line %d: %s gave %d:\n%s", __LINE__, command, result, printed); exit(1); } \
} while (0)

static void check_first() {
    CHECK(has("/usr/bin/app", "app 1") && has("/usr/bin/app-again", "app 1") && has("/usr/bin/thing", "thing") && has("/usr/bin/other", NULL));
    CHECK(has("/lib/liba.so.1.0", "liba 1") && has("/lib/liba.so.1", "liba 1") && has("/lib/libb.so.1", "libb 2") && has("/lib/libfromother.so", "libb 2"));
    CHECK(has("/usr/share/app/old.txt", "old") && path_kind("/usr/share/man") == 0 && has("/etc/app.conf", "setting 1") && path_kind("/usr/share/app/empty") == 2);
    CHECK(has("/usr/share/app/1.0/deep/x", "deep") && has("/usr/share/app/1/deep/x", "deep") && has("/usr/share/app/loop", NULL) && has("/usr/share/app/gone", NULL));
    CHECK(has("/usr/share/app/1/a-very-long-name-that-has-more-than-one-hundred-letters-so-that-it-needs-a-special-header-before-it.txt", "long"));
    CHECK(has("/programs/mine", "mine") && path_kind("/usr/share/app/bad:name") == 0 && path_kind("/boot") == 0 && has("/usr/share/app/top", NULL));
}
static void check_second() {
    CHECK(has("/usr/bin/app", "app 2") && has("/usr/bin/app-again", "app 2") && has("/usr/bin/thing", "thing"));
    CHECK(has("/lib/liba.so.1.0", NULL) && has("/lib/liba.so.1.1", "liba 1.1") && has("/lib/liba.so.1", "liba 1.1") && has("/lib/libb.so.1", "libb 3") && has("/lib/libfromother.so", "libb 3"));
    CHECK(has("/usr/share/app/old.txt", NULL) && has("/usr/share/app/new.txt", "new") && path_kind("/usr/share/app/1") == 0 && path_kind("/usr/share/app/1.0") == 0);
    CHECK(path_kind("/usr/share/app/empty") == 0 && has("/programs/mine", "mine"));
}
static void check_empty_at(int line) {
    FILE* list = popen("cd " ROOT " && find . -type f | grep -v '^./lib/debian/trixie' | sort | tr '\\n' ' '; find usr/bin usr/share/* usr/lib/* etc/* lib/* 2>/dev/null | grep -v lib/debian", "r");
    char text[2000] = "";
    size_t size = fread(text, 1, sizeof(text) - 1, list);
    text[size] = 0;
    pclose(list);
    if (strcmp(text, "./programs/mine ") != 0) { printf("FAILED line %d: left after removing: %s\n", line, text); exit(1); }
}

#define check_empty() check_empty_at(__LINE__)
static void test_commands() {
    reset(); make_first();
    RUN("", 1, "linux install nano"); RUN("list", 0, "Nothing is installed"); RUN("remove app", 1, "isn't installed"); CHECK(path_kind("/lib") == 0);
    drive = "hd1"; RUN("install app", 1, "cd hd0:/"); CHECK(path_kind("/lib") == 0); drive = "hd0";
    RUN("install nothing", 1, "no package with the name nothing"); RUN("install needy", 1, "needy needs nowhere (>= 1), which Debian doesn't have"); RUN("install picky", 1, "picky needs liba (>= 1.5)");
    RUN("install app", 0, "4 packages"); check_first();
    RUN("list", 0, "app 1.0-1\n"); CHECK(strstr(printed, "liba 1.0 (needed by others)") && !strstr(printed, "not finished"));
    RUN("install app", 0, "already installed"); RUN("update", 0, "up to date");
    RUN("remove liba", 0, "liba stays"); CHECK(!strstr(printed, "Done"));
    RUN("install clash", 1, "/usr/bin/APP is there already, from the package app"); check_first(); CHECK(path_kind("/usr/bin/big") == 1);
    CHECK(path_kind("/usr/lib/big/big") == 1 && path_kind("/usr/lib/big/big-3") == 0);
    // other names that only differ in capital letters are left out
    RUN("install similar", 0, "/usr/share/app/oLD.txt is left out: app has this name.");
    check_first(); CHECK(has("/usr/share/app/own", "own") && strstr(printed, "/usr/share/app/1.0/deep/X is left out"));
    RUN("list", 0, "similar 1\n"); CHECK(!strstr(printed, "not finished"));
    RUN("remove similar", 0, "Done"); check_first(); CHECK(has("/usr/share/app/own", NULL));
    write_real("/etc/app.conf", "changed");
    RUN("install less", 0, "Done"); CHECK(has("/usr/bin/pager", "less 1")); RUN("remove less", 0, "Done"); CHECK(has("/usr/bin/pager", NULL));
    write_real("/usr/bin/pager", "mine"); RUN("install less", 0, "Done"); RUN("remove less", 0, "Done"); CHECK(has("/usr/bin/pager", "mine")); remove(real_path("/usr/bin/pager"));

    make_second(); // also to see that everything gets updated if one needs it
    RUN("install extra", 0, "Done"); check_second(); CHECK(has("/etc/app.conf", "changed"));
    RUN("update", 0, "up to date"); RUN("install giver", 0, "already installed");
    make_first(); RUN("update", 1, "this list is older than the last one"); make_second();
    RUN("remove app extra", 0, "Done"); RUN("list", 0, "giver 1\n"); CHECK(path_kind("/usr/bin/thing") == 1 && path_kind("/usr/bin/app") == 0 && !strstr(printed, "liba"));
    RUN("remove giver", 0, "Done"); check_empty();

    // never replace or remove the files of others
    write_real("/lib/libb.so.1", "my own"); RUN("install app", 1, "/lib/libb.so.1 is there already. Remove or rename it first.");
    CHECK(has("/lib/libb.so.1", "my own") && path_kind("/usr/bin/app") == 0);
    remove(real_path("/lib/libb.so.1")); RUN("install app", 0, "Done"); RUN("remove app", 0, "Done"); check_empty();
    // the network can be gone for a moment, or for longer
    num_silent = 1000; RUN("install app", 1, "no answer"); check_empty();
    num_silent = 1; silence = "stopped"; RUN("install app", 1, "stopped"); check_empty(); silence = "no answer";
    num_silent = 0;
    is_site_broken = true; RUN("install app", 1, "this isn't the file that Debian signed"); check_empty(); is_site_broken = false;
    num_silent = 4; RUN("install app", 0, "Trying again"); num_silent = 0; reset();
}

// What scripts do on Debian
static void test_setup() {
    reset(); make_first();
    RUN("install types", 0, "Done"); CHECK(!strstr(printed, "Preparing") && path_kind("/usr/share/mime/mime.cache") == 0);
    RUN("install mimer", 0, "Preparing file types\nDone"); CHECK(has("/usr/share/mime/mime.cache", "made"));
    RUN("install less", 0, "Done"); CHECK(!strstr(printed, "Preparing")); RUN("update", 0, "up to date"); CHECK(!strstr(printed, "Preparing"));
    RUN("install typer", 0, "Preparing"); RUN("remove typer", 0, "Preparing"); CHECK(has("/usr/share/mime/text/plain.xml", "made") && has("/usr/share/mime/packages/types.xml", "types"));
    remove(real_path("/usr/share/mime/mime.cache")); RUN("update", 0, "Preparing"); // it was stopped, or an older version didn't do it
    program_result = 1; remove(real_path("/usr/share/mime/mime.cache")); RUN("update", 0, "That didn't work"); program_result = 0;
    RUN("remove mimer", 0, "Done"); CHECK(!strstr(printed, "Preparing") && path_kind("/usr/share/mime/text") == 0); RUN("remove types less", 0, "Done"); check_empty();
    for (int i = 0, code = 77; code == 77; i++) {
        reset(); make_first(); code = run("install mimer types", i);
        RUN("install mimer types", 0, ""); CHECK(has("/usr/share/mime/mime.cache", "made"));
        code = run("remove mimer types", i) == 77 ? 77 : code; if (code == 77) RUN("install mimer types", 0, ""); else continue;
        CHECK(has("/usr/share/mime/mime.cache", "made") && has("/usr/share/mime/packages/types.xml", "types")); RUN("remove mimer types", 0, "Done"); check_empty();
    }
}

// Make everything as it was with version 1.0.
static void make_old() {
    CHECK(system("cd " ROOT " && for f in usr/bin/*; do mv $f programs/; done && rmdir usr/bin && sed -i '/^.usr.bin.$/d; s/^.usr.bin/\\/programs/; s/coreutils findutils grep sed //' lib/debian/*.txt") == 0);
}
static void test_moving() {
    reset(); make_first();
    for (system_number = 0; system_number < SYSTEM_NEEDED; system_number += SYSTEM_NEEDED - 1) { RUN("install git", 1, "needs Folf-OS 2.6"); CHECK(path_kind("/lib") == 0); }
    RUN("install git", 0, "6 packages"); RUN("install app", 0, "Done"); CHECK(has("/usr/bin/sed", "small") && has("/usr/bin/git", "git 1"));
    RUN("remove sed", 0, "sed stays"); make_old(); CHECK(has("/programs/git", "git 1") && path_kind("/usr/bin") == 0);
    RUN("update", 0, "up to date"); check_first(); CHECK(has("/usr/bin/git", "git 1") && has("/programs/git", NULL) && has("/programs/app", NULL));
    RUN("remove sed", 0, "sed stays"); CHECK(has("/usr/bin/sed", "small"));
    // the package from 1.0 didn't have them yet
    make_old(); RUN("remove sed grep findutils coreutils", 0, "Done"); CHECK(has("/programs/sed", NULL)); RUN("update", 0, "4 packages"); CHECK(has("/usr/bin/sed", "small") && has("/usr/bin/git", "git 1"));
    make_old(); RUN("remove app git", 0, "Done"); check_empty();
    // something else is in the way
    RUN("install app", 0, "Done"); make_old(); mkdir(real_path("/usr/bin"), 0755); write_real("/usr/bin/app", "my own");
    RUN("update", 1, "/usr/bin/app is there already. Remove"); CHECK(has("/programs/app", "app 1") && has("/usr/bin/app", "my own"));
    remove(real_path("/usr/bin/app")); RUN("update", 0, "up to date"); RUN("remove app", 0, "Done"); check_empty();

    for (int i = 0, code = 77; code == 77; i++) {
        reset(); make_first(); RUN("install app", 0, "Done"); make_old(); if (i % 3 == 0) make_second();
        code = run("update", i); CHECK(has("/programs/mine", "mine"));
        if (i % 3 == 2) { // the next one is stopped as well
            run("update", 2);
        }
        if (i % 2 == 0) { RUN("update", 0, ""); if (i % 3 == 0) check_second(); else check_first(); CHECK(has("/programs/app", NULL)); }
        RUN("remove app", 0, ""); check_empty();
    }
}

// Stop at every change to the disk and every download, and then do it again.
static void test_stops() {
    int stops = 0;
    for (int i = 0, code = 77; code == 77; i++, stops++) {
        reset(); make_first();
        code = run("install app", i); CHECK(has("/programs/mine", "mine"));
        if (i % 2) { RUN("install app", 0, ""); check_first(); RUN("list", 0, "app"); CHECK(!strstr(printed, "not finished")); }
        else if ((path_kind("/lib/debian/app.txt") || path_kind("/lib/debian/app.new"))) { RUN("remove app", 0, ""); check_empty(); }
    }
    for (int i = 0, code = 77; code == 77; i++, stops++) {
        reset(); make_first(); RUN("install app", 0, "Done"); make_second();
        code = run("update", i);
        if (i % 2) { RUN("update", 0, ""); check_second(); RUN("list", 0, "app"); CHECK(!strstr(printed, "not finished")); }
        RUN("remove app", 0, ""); check_empty();
    }
    for (int i = 0, code = 77; code == 77; i++, stops++) {
        reset(); make_first(); RUN("install app", 0, "Done");
        code = run("remove app", i);
        if (code == 77) { RUN("install app", 0, ""); check_first(); RUN("remove app", 0, "Done"); }
        check_empty();
    }
    CHECK(stops > 100);
}

// ---- Parts ----

static void test_versions() {
    const char* tests[][2] = { { "1.0~rc1", "1.0" }, { "1.0", "1.0a" }, { "1.0a", "1.0+" }, { "2", "1:0" }, { "1.9", "1.10" }, { "1.0", "1.0-1" }, { "1.0-1", "1.0-1+deb13u1" },
        { "1.0~~", "1.0~" }, { "a", "b" }, { "2.41-12", "2.41-12+deb13u1" }, { "1:2.47.3-0", "1:2.47.3-." }, { "99999999999999999999998", "99999999999999999999999" } };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        struct Text a = get_text(tests[i][0]), b = get_text(tests[i][1]);
        if (!(compare_versions(a, b) < 0 && compare_versions(b, a) > 0 && compare_versions(a, a) == 0)) { printf("FAILED: %s < %s\n", tests[i][0], tests[i][1]); exit(1); }
    }
    CHECK(compare_versions(get_text("1.01-0"), get_text("0:1.1")) == 0);
    struct Need need = read_need(get_text(" a:any (<< 2) [amd64] "));
    CHECK(text_is(need.name, "a") && need_allows(&need, get_text("1")) && !need_allows(&need, get_text("2")) && !need_allows(&need, get_text("")));
}

static void test_xz() {
    // "Folf-OS " 40 times and a few other letters, packed by the real xz
    static const uint8_t packed[] = { LINUX_TEST_XZ };
    char wanted[400] = "", to[400];
    for (int i = 0; i < 40; i++) strcat(wanted, "Folf-OS ");
    strcat(wanted, "abcabcabd");
    CHECK(xz_size(packed, sizeof(packed)) == strlen(wanted) && xz_unpack(packed, sizeof(packed), (uint8_t*) to, strlen(wanted)) && !memcmp(to, wanted, strlen(wanted)));
    for (size_t size = 0; size < sizeof(packed); size++) {
        uint8_t* part = malloc(size + 1);
        memcpy(part, packed, size); xz_unpack(part, size, (uint8_t*) to, strlen(wanted)); CHECK(xz_size(part, size) == 0); free(part);
    }
    srand(1);
    for (int i = 0; i < 20000; i++) {
        uint8_t* part = malloc(sizeof(packed));
        memcpy(part, packed, sizeof(packed)); part[rand() % sizeof(packed)] ^= 1 << rand() % 8; part[rand() % sizeof(packed)] = rand();
        xz_size(part, sizeof(packed)); xz_unpack(part, sizeof(packed), (uint8_t*) to, strlen(wanted)); free(part);
    }
}

#undef trust_read
static void test_signature() {
    static char text[] = LINUX_TEST_SIGNED;
    char room[sizeof(text)], value[20];
    struct Release release;
    CHECK(trust_read(text, strlen(text), room, &release) == NULL);
    CHECK(release_get(&release, "Codename", value, sizeof(value)) && !strcmp(value, "trixie") && strstr(room, "\n- a line") && !strstr(room, "SIGNATURE"));
    char* start = strstr(text, "Codename");
    for (char* at = start; *at; at++) {
        bool is_text = at < strstr(text, "-----BEGIN PGP SIGNATURE");
        if (is_text || (at - text) % 7 == 0) {
            char old = *at;
            *at = old == 'x' ? 'y' : 'x';
            if (strncmp(at, "=", 1) && is_text) CHECK(trust_read(text, strlen(text), room, &release) != NULL);
            else trust_read(text, strlen(text), room, &release);
            *at = old;
        }
    }
    for (size_t size = 0; size < strlen(text) - 60; size += 11) CHECK(trust_read(text, size, room, &release) != NULL);
}

static void test_damaged_packages() {
    make_first();
    struct Buffer* deb = &site[0].data;
    static struct Buffer tar;
    static struct TarItem item;
    CHECK(deb_unpack(deb, &tar) == NULL);
    srand(2);
    for (int i = 0; i < 20000; i++) {
        struct Buffer copy = { malloc(tar.size), tar.size, tar.size };
        size_t position = 0;
        int result;
        memcpy(copy.data, tar.data, tar.size);
        for (int j = 0; j < 3; j++) copy.data[rand() % copy.size] = rand();
        if (i % 2) for (size_t at = 0; at + 512 <= copy.size; at += 512) if (!memcmp(copy.data + at + 257, "ustar", 5)) { // keep the sum right
            unsigned sum = 0;
            for (int j = 0; j < 512; j++) sum += j >= 148 && j < 156 ? ' ' : (uint8_t) copy.data[at + j];
            sprintf(copy.data + at + 148, "%06o", sum);
        }
        while ((result = tar_next(&copy, &position, &item)) > 0) CHECK(strlen(item.path) < TAR_PATH_SIZE && !strstr(item.path, "/../") && item.data + item.size <= copy.data + copy.size);
        free(copy.data);
    }
}

int main() {
    memset(big, 'b', 300000);
    char folder[] = "/tmp/folf-os-test-XXXXXX", command[60];
    CHECK(mkdtemp(folder) && chdir(folder) == 0);
    test_versions();
    test_xz();
    test_signature();
    test_damaged_packages();
    test_commands();
    test_setup();
    test_moving();
    test_stops();
    snprintf(command, sizeof(command), "rm -r %s", folder);
    CHECK(system(command) == 0);
    printf("linux packages: all tests passed\n");
}
