// Tests for the drive checker. Runs on the build machine: make test
// Give it a folder to also save repaired disk images there.
#include "drive_check.h"
#include "exfat.h"
#include "fat_parts.h"
#include "string.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s (kind %d, step %d)\n", __FILE__, __LINE__, #condition, kind, step); \
        exit(1); \
    } \
} while (0)

static int kind; // FAT16, FAT32 or exFAT
static int step;
static long num_blocks;

void* memory_alloc(size_t size) { num_blocks++; return calloc(1, size); }
void memory_free(void* memory) { num_blocks -= memory != NULL; free(memory); }

// ---- A pretended disk ----

#define START 100
static uint8_t* disk;
static uint8_t* kept;
static size_t size;
static size_t active; // nothing is ever written after this, so only this much is copied
static int writes_left = -1; // then nothing more arrives, as if the power were off
static int num_writes;

static bool disk_read(struct BlockDevice* device, uint64_t sector, void* data) {
    if (sector >= device->num_sectors) return false;
    memcpy(data, disk + sector * 512, 512);
    return true;
}
static bool disk_write(struct BlockDevice* device, uint64_t sector, const void* data) {
    (void) device;
    CHECK(sector >= START && (active == 0 || (sector + 1) * 512 <= active));
    num_writes++;
    if (writes_left == 0) return true;
    writes_left -= writes_left > 0;
    memcpy(disk + sector * 512, data, 512);
    return true;
}
static bool disk_flush(struct BlockDevice* device) { (void) device; return true; }
static struct BlockDevice device = { .read = disk_read, .write = disk_write, .flush = disk_flush };
static struct FatVolume volume;

static void mount() { CHECK(fat_mount(&volume, &device, START, device.num_sectors - START)); }

// ---- What is on it ----

#define MOST_FILES 400
static struct { char path[64]; uint32_t size; } files[MOST_FILES];
static int num_files;
static void set_path(char* to, const char* from) { memcpy(to, from, strlen(from) + 1); }
static uint32_t cluster_size;

static uint8_t byte_of(int number, uint32_t place) { return (number * 31 + place * 7 + place / 512 * 13) & 0xFF; }

static bool write_file(const char* path, int number, uint32_t length) {
    static uint8_t data[2000000];
    CHECK(length <= sizeof(data));
    for (uint32_t i = 0; i < length; i++) data[i] = byte_of(number, i);
    return fat_write_whole(&volume, path, data, length) == FAT_OK;
}
static void add_file(const char* path, uint32_t length) {
    CHECK(num_files < MOST_FILES && write_file(path, num_files, length));
    set_path(files[num_files].path, path);
    files[num_files++].size = length;
}
// Is a file complete? 2 if it isn't there, and 1 if only its start is.
static int look(int number, uint32_t* found) {
    struct FatEntry entry; struct FatFile file; uint8_t data[512]; uint32_t length, place = 0;
    *found = 0;
    if (fat_find(&volume, files[number].path, &entry) != FAT_OK) return 2;
    fat_open(&volume, &entry, &file);
    while (true) {
        CHECK(fat_read(&file, data, &length) == FAT_OK);
        if (length == 0) break;
        for (uint32_t i = 0; i < length; i++) if (data[i] != byte_of(number, place + i)) return 3;
        place += length;
    }
    *found = place;
    return place == files[number].size ? 0 : 1;
}
static int count_bad(int* missing) {
    uint32_t length; int bad = 0;
    *missing = 0;
    for (int i = 0; i < num_files; i++) { int result = look(i, &length); bad += result != 0; *missing += result == 2; }
    return bad;
}

// Go through everything, as others would. What is there must be good.
static int num_found;
static void walk(FatPlace folder, int depth) {
    struct FatEntry entry; uint32_t index = 0; enum FatResult result;
    CHECK(depth < 200);
    while ((result = fat_next_entry(&volume, folder, &index, &entry)) == FAT_OK) {
        num_found++;
        if (entry.is_folder) { walk(entry.cluster, depth + 1); continue; }
        struct FatFile file; uint8_t data[512]; uint32_t length; uint64_t place = 0;
        fat_open(&volume, &entry, &file);
        do { CHECK(fat_read(&file, data, &length) == FAT_OK); place += length; } while (length > 0);
        CHECK(place == entry.size);
    }
    CHECK(result == FAT_NOT_FOUND);
}

static void fill() {
    char path[64];
    num_files = 0;
    CHECK(fat_make_folder(&volume, "/one") == FAT_OK && fat_make_folder(&volume, "/one/two with a long name") == FAT_OK);
    CHECK(fat_make_folder(&volume, "/many") == FAT_OK && fat_make_folder(&volume, "/Empty folder") == FAT_OK);
    add_file("/first.txt", 100); add_file("/Zero bytes", 0); add_file("/one/big file.bin", 700000);
    add_file("/one/two with a long name/The name of this one is quite long.dat", 5 * cluster_size);
    add_file("/one/two with a long name/b.bin", cluster_size + 1); add_file("/last.bin", 3 * cluster_size - 1);
    for (int i = 0; i < 150; i++) { snprintf(path, 64, "/many/file number %d.txt", i); add_file(path, i * 37 % 3000); }
    CHECK(fat_set_clean(&volume));
}

static void new_drive() {
    static const uint32_t sizes[] = { 32768, 1100000, 40000 };
    device.num_sectors = START + sizes[kind];
    size = device.num_sectors * 512;
    active = 0;
    free(disk); free(kept);
    disk = calloc(1, size); kept = malloc(8 << 20);
    CHECK(disk != NULL && kept != NULL);
    CHECK(kind == 2 ? exfat_format(&device, START, sizes[kind], 7) : fat_format(&device, START, sizes[kind]));
    mount();
    CHECK(volume.is_fat32 == (kind == 1) && volume.is_exfat == (kind == 2));
    cluster_size = volume.sectors_per_cluster * 512;
    fill();
    active = 8 << 20;
    memcpy(kept, disk, active);
}
static void reset() { memcpy(disk, kept, active); writes_left = -1; mount(); }

static uint32_t turns_left = UINT32_MAX;
static bool go_on() { return turns_left-- > 0; }
static struct DriveReport report;
static bool is_open_now() { return disk[START * 512 + (kind == 0 ? 37 : kind == 1 ? 65 : 106)] & (kind == 2 ? 2 : 1); }

// Look, repair, and look again. The first report stays.
static void repair() {
    static uint8_t before[8 << 20];
    struct DriveReport second;
    mount();
    memcpy(before, disk, active);
    num_writes = 0;
    CHECK(drive_check(&volume, false, go_on, &report) == FAT_OK);
    CHECK(num_blocks == 0);
    if (drive_check_found(&report)) CHECK(num_writes == 0 && memcmp(before, disk, active) == 0); // it only looks
    CHECK(drive_check(&volume, true, go_on, &second) == FAT_OK);
    CHECK(report.files == second.files && report.folders == second.folders && report.mistakes == second.mistakes);
    CHECK(report.shortened == second.shortened && report.removed == second.removed && report.left == second.left);
    CHECK(report.lost_space == second.lost_space && memcmp(report.names, second.names, sizeof(report.names)) == 0);
    mount();
    CHECK(drive_check(&volume, true, go_on, &second) == FAT_OK);
    if (report.left == 0) {
        CHECK(second.mistakes == 0 && second.shortened == 0 && second.removed == 0 && second.left == 0 && !is_open_now());
        CHECK(second.lost_space == 0 || report.is_space_kept || (kind == 2 && step >= 1000)); // it may have been a stranger's
        CHECK(drive_check(&volume, false, go_on, &second) == FAT_OK && !drive_check_found(&second));
    }
    mount();
    if (report.left == 0) walk(0, 0);
}

// ---- One mistake at a time ----

static void find(const char* path, struct FatEntry* entry) { CHECK(fat_find(&volume, path, entry) == FAT_OK); }
static uint32_t link_of(uint32_t cluster) { FatPlace next; CHECK(fat_get_next(&volume, cluster, &next)); return next; }
static void set_link(uint32_t cluster, uint32_t next) { CHECK(fat_change_next(&volume, cluster, next) && fat_save_table(&volume)); }
static void save() { CHECK(fat_set_clean(&volume)); }

// On exFAT, files that were written at once have no chain. This one gets one.
static uint32_t make_broken_up(const char* path) {
    struct FatEntry entry; struct FatFile file; uint8_t data[512] = { 0 };
    int number = num_files;
    fat_create(&volume, &file);
    struct FatFile other;
    fat_create(&volume, &other);
    uint32_t total = 6 * cluster_size;
    for (uint32_t i = 0; i < total; i += 512) {
        for (int j = 0; j < 512; j++) data[j] = byte_of(number, i + j);
        CHECK(fat_write(&file, data, 512) == FAT_OK && fat_write(&other, data, 512) == FAT_OK);
    }
    fat_cancel(&other);
    CHECK(fat_finish(&file, path) == FAT_OK);
    set_path(files[num_files].path, path); files[num_files++].size = total;
    find(path, &entry);
    CHECK(run_of(entry.cluster) == 0);
    return entry.cluster;
}

static void expect(uint32_t mistakes, uint32_t shortened, uint32_t removed, uint32_t left, uint32_t lost) {
    repair();
    if (report.mistakes != mistakes || report.shortened != shortened || report.removed != removed || report.left != left || report.lost_space != (uint64_t) lost * cluster_size)
        printf("mistakes %u shortened %u removed %u left %u lost %lu\n", report.mistakes, report.shortened, report.removed, report.left, (unsigned long) (report.lost_space / cluster_size));
    CHECK(report.mistakes == mistakes && report.shortened == shortened && report.removed == removed && report.left == left);
    CHECK(report.lost_space == (uint64_t) lost * cluster_size);
}

static uint64_t entry_place(const struct FatEntry* entry, uint32_t index) {
    uint8_t* data;
    CHECK(fat_load_entry(&volume, entry->folder, index, &data) == FAT_OK);
    return volume.folder_sector * 512 + (data - volume.folder_cache);
}

static void test_mistakes() {
    struct FatEntry entry, other; uint32_t length; int missing;
    int base = num_files;

    step = 1; reset(); expect(0, 0, 0, 0, 0);
    CHECK(report.files == 156 && report.folders == 4 && !report.was_open && count_bad(&missing) == 0);

    // somebody left, and nothing is wrong
    step = 2; reset(); CHECK(fat_set_dirty(&volume)); mount();
    CHECK(volume.stays_dirty && fat_set_clean(&volume) && is_open_now());
    CHECK(drive_check(&volume, false, go_on, &report) == FAT_OK && report.was_open && !is_open_now() && !volume.stays_dirty);

    // space that belongs to nothing
    step = 3; reset();
    { struct FatFile file; uint8_t data[512] = { 1 }; fat_create(&volume, &file);
      for (uint32_t i = 0; i < 5 * cluster_size; i += 512) CHECK(fat_write(&file, data, 512) == FAT_OK); }
    expect(0, 0, 0, 0, 5); CHECK(!report.is_space_kept && report.was_open && count_bad(&missing) == 0);

    // a chain that is too long, too short, leads nowhere, and goes around
    for (int i = 0; i < 4; i++) {
        step = 10 + i; reset(); num_files = base;
        uint32_t first = make_broken_up("/chain.bin"), third = link_of(link_of(first)), last = first;
        while (link_of(last) != END_OF_CHAIN) last = link_of(last);
        if (i == 0) {
            uint32_t extra = make_broken_up("/extra.bin"); num_files--; find("/extra.bin", &entry);
            set_link(last, extra); CHECK(fat_remove_name(&volume, &entry) == FAT_OK);
        } else set_link(third, i == 1 ? END_OF_CHAIN : i == 2 ? volume.num_clusters + 2 : first);
        save();
        if (i == 0) expect(1, 0, 0, 0, 6); else expect(0, 1, 0, 0, 3);
        CHECK(look(base, &length) == (i == 0 ? 0 : 1) && length == (i == 0 ? 6 : 3) * cluster_size);
        CHECK(i == 0 || (report.is_space_kept && strcmp(report.names[0], "chain.bin") == 0));
        num_files = base; CHECK(count_bad(&missing) == 0);
    }

    // two files with the same end
    step = 20; reset(); num_files = base;
    { uint32_t a = make_broken_up("/a.bin"), b = make_broken_up("/b.bin"); set_link(link_of(b), link_of(a)); save();
      expect(0, 1, 0, 0, 4);
      int x = look(base, &length), y = look(base + 1, &length); CHECK((x == 0) != (y == 0)); num_files = base; CHECK(count_bad(&missing) == 0); }

    // the power went off while it got another name
    step = 21; reset(); find("/one/big file.bin", &entry);
    { struct FatEntry renamed = entry; writes_left = -1; num_writes = 0;
      CHECK(fat_rename(&volume, &renamed, "/other name", NULL) == FAT_OK); int total = num_writes;
      bool was_twice = false;
      for (int i = 0; i < total; i++) { reset(); find("/one/big file.bin", &entry); writes_left = i; fat_rename(&volume, &entry, "/other name", NULL); writes_left = -1; mount();
        bool has_two = fat_find(&volume, "/one/big file.bin", &entry) == FAT_OK && fat_find(&volume, "/other name", &other) == FAT_OK;
        was_twice |= has_two;
        repair(); CHECK(report.shortened == 0 && report.removed == 0 && (!has_two || report.mistakes > 0));
        set_path(files[2].path, fat_find(&volume, "/other name", &other) == FAT_OK ? "/other name" : "/one/big file.bin");
        CHECK(count_bad(&missing) == 0); set_path(files[2].path, "/one/big file.bin"); }
      CHECK(was_twice); }

    // a folder that leads nowhere, which nobody could open
    step = 22; reset(); find("/one/two with a long name", &entry);
    { uint64_t place = entry_place(&entry, kind == 2 ? entry.first_index + 1 : entry.last_index);
      set16(disk + place + (kind == 2 ? 20 : 26), 0xFFF0); set16(disk + place + (kind == 2 ? 22 : 20), kind == 0 ? 0 : 0xFFF); mount();
      if (kind == 2) { CHECK(drive_check(&volume, false, go_on, &report) == FAT_OK && report.mistakes == 1 && report.removed == 1); repair(); } else repair();
      CHECK(report.removed == 1 && report.is_space_kept && strcmp(report.names[0], "two with a long name") == 0);
      CHECK(count_bad(&missing) == 2 && missing == 2 && fat_make_folder(&volume, "/one/two with a long name") == FAT_OK); }

    if (kind != 2) {
        // the copy of the table
        step = 30; reset(); disk[(volume.fat_start + volume.sectors_per_fat) * 512 + 300] ^= 0x55; expect(1, 0, 0, 0, 0);
        // where a folder thinks that it is
        step = 31; reset(); find("/one/two with a long name", &entry); uint8_t* dots = disk + fat_cluster_sector(&volume, entry.cluster) * 512;
        set16(dots + 26, 3); set16(dots + 32 + 26, 77); expect(1, 0, 0, 0, 0); CHECK(get16(dots + 26) == first_of(entry.cluster) && get16(dots + 58) != 77);
        // something else is where a folder should be
        step = 32; reset(); find("/one/two with a long name", &entry); memset(disk + fat_cluster_sector(&volume, entry.cluster) * 512, 'x', 512);
        expect(0, 0, 0, 1, 7); CHECK(report.is_space_kept && count_bad(&missing) == 2);
        // an empty file with a place
        step = 33; reset(); find("/Zero bytes", &entry); set16(disk + entry_place(&entry, entry.last_index) + 26, 9); expect(1, 0, 0, 0, 0);
        // bad places of the disk stay marked
        step = 34; reset(); fat_change_next(&volume, volume.num_clusters, kind == 1 ? 0x0FFFFFF7 : 0xFFF7); CHECK(fat_save_table(&volume)); save();
        expect(0, 0, 0, 0, 0); CHECK(link_of(volume.num_clusters) == (kind == 1 ? 0x0FFFFFF7 : 0xFFF7));
    } else {
        // wrong checksum
        step = 40; reset(); find("/first.txt", &entry); disk[entry_place(&entry, entry.first_index) + 2] ^= 1; expect(1, 0, 0, 0, 0); CHECK(count_bad(&missing) == 0);
        // the first part of a name is gone, and then another one
        step = 41; reset(); find("/first.txt", &entry); disk[entry_place(&entry, entry.first_index)] &= 0x7F; expect(1, 0, 0, 0, 1); CHECK(count_bad(&missing) == 1 && missing == 1);
        step = 42; reset(); find("/first.txt", &entry); disk[entry_place(&entry, entry.last_index)] &= 0x7F; expect(0, 0, 1, 0, 1); CHECK(report.is_space_kept && count_bad(&missing) == 1);
        // it is used, but not marked. A new file would go there.
        step = 43; reset(); find("/one/big file.bin", &entry); CHECK(exfat_mark(&volume, first_of(entry.cluster), 9, false)); save(); expect(1, 0, 0, 0, 0);
        bool is_used; CHECK(exfat_is_used(&volume, first_of(entry.cluster) + 8, &is_used) && is_used && count_bad(&missing) == 0);
        // longer than the drive
        step = 44; reset(); find("/one/big file.bin", &entry); disk[entry_place(&entry, entry.first_index + 1) + 24 + 5] = 9; mount(); CHECK(drive_check(&volume, false, go_on, &report) == FAT_OK);
        CHECK(report.shortened > 0); repair();
        // bad places
        step = 45; reset(); uint32_t last = volume.num_clusters; CHECK(exfat_mark(&volume, last, 1, true)); CHECK(fat_change_next(&volume, last, 0xFFFFFFF7) && fat_save_table(&volume)); save();
        expect(0, 0, 0, 0, 0);
    }

    // stopping early changes nothing that isn't right
    step = 50; reset(); turns_left = 0; CHECK(drive_check(&volume, true, go_on, &report) == FAT_NOT_ALLOWED && num_blocks == 0); turns_left = UINT32_MAX;
    mount(); expect(0, 0, 0, 0, 0); CHECK(count_bad(&missing) == 0);
}

// ---- The power goes off at any moment ----

static void work() {
    struct FatEntry entry;
    write_file("/one/new file with a name.bin", 999, 9 * cluster_size + 5);
    fat_make_folder(&volume, "/one/new folder");
    write_file("/one/new folder/x.bin", 998, 2 * cluster_size);
    if (fat_find(&volume, "/one/new file with a name.bin", &entry) == FAT_OK) fat_remove(&volume, &entry);
    if (fat_find(&volume, "/one/new folder/x.bin", &entry) == FAT_OK) fat_rename(&volume, &entry, "/x moved to here.bin", NULL);
    for (int i = 0; i < 20; i++) { char path[64]; snprintf(path, 64, "/many/new %d", i); write_file(path, 997, 100); }
    fat_set_clean(&volume);
}
static void test_power_cuts() {
    int missing, was_open = 0;
    reset(); num_writes = 0; work(); int total = num_writes;
    int jump = kind == 1 ? 3 : 1; // that one takes the longest
    for (step = 0; step < total; step += jump) {
        reset(); writes_left = step; work(); writes_left = -1;
        repair();
        CHECK(report.shortened == 0 && report.removed == 0 && report.left == 0 && !report.is_space_kept);
        CHECK(report.was_open || !drive_check_found(&report));
        was_open += report.was_open;
        if (step % 16 == 0) CHECK(count_bad(&missing) == 0);
    }
    CHECK(was_open > 0);
}

// ---- Anything can be broken ----

static void test_random(int rounds) {
    uint64_t from = volume.fat_start, table = volume.fat_start + (150 * 2 + 800) * 4 / 512 + 2;
    uint64_t data = kind == 0 ? volume.root_start : volume.data_start;
    for (step = 1000; step < 1000 + rounds; step++) {
        reset(); srand(step);
        for (int i = rand() % 12 + 1; i > 0; i--) {
            uint64_t sector = rand() % 2 ? from + rand() % (table - from) : data + rand() % 900;
            if (kind == 2 && sector >= volume.bitmap_start && sector < volume.data_start + 4 * volume.sectors_per_cluster) continue; // then it can't be mounted
            uint8_t* place = disk + sector * 512 + rand() % 128 * 4;
            switch (rand() % 4) {
                case 0: place[rand() % 4] ^= 1 << rand() % 8; break;
                case 1: set32(place, rand() % 1500); break;
                case 2: memset(place, rand(), 4); break;
                case 3: memset(disk + sector * 512, rand() % 2 ? 0 : rand(), 512); break;
            }
        }
        if (!fat_mount(&volume, &device, START, device.num_sectors - START)) continue;
        repair();
    }
}

static void save_image(const char* folder) {
    char path[200];
    reset(); uint32_t first = make_broken_up("/chain.bin"); set_link(link_of(first), first);
    struct FatEntry entry; find("/one/big file.bin", &entry); CHECK(fat_remove_name(&volume, &entry) == FAT_OK);
    repair();
    snprintf(path, sizeof(path), "%s/%d.img", folder, kind);
    FILE* file = fopen(path, "wb"); CHECK(file != NULL && fwrite(disk + START * 512, 1, size - START * 512, file) == size - START * 512); fclose(file);
}

static void run(const char* folder) {
    new_drive();
    test_mistakes();
    num_files = 156;
    if (folder != NULL) { save_image(folder); return; }
    test_power_cuts();
    test_random(kind == 1 ? 60 : 1500);
}

int main(int argc, char** argv) {
    // all kinds at the same time
    for (kind = 0; kind < 3; kind++) if (fork() == 0) { run(argc > 1 ? argv[1] : NULL); exit(0); }
    bool is_good = true;
    for (int i = 0; i < 3; i++) { int status; wait(&status); is_good &= status == 0; }
    if (!is_good) return 1;
    printf("Drive check tests passed\n");
}
