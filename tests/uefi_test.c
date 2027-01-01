// Tests for the loader for UEFI. Runs on the build machine: make test
//
// This pretends to be UEFI and runs the whole loader, until it would start the kernel.
// Then boot_info.c, the part of the kernel that reads the result, must find everything.
#define _GNU_SOURCE
#include "../src/uefi/kernel_file.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

char* strstr(const char* text, const char* part);

static jmp_buf started;
#define kernel_file_start real_kernel_file_start
const uint8_t enter_kernel[1], enter_kernel_end[1];
#include "../src/uefi/kernel_file.c"
#undef kernel_file_start
#define info info_list // boot_info.c has one too
#include "../src/uefi/info.c"
#undef info
#include "../src/impl/x86_64/boot_info.c"
#include "../src/uefi/disk.c"
#include "../src/uefi/loader.c"

static uint8_t moved_info[0x10000] __attribute__((aligned(8)));
void* pages_alloc_low(uint64_t count) { return count * 4096 <= sizeof(moved_info) ? moved_info : NULL; }

__attribute__((noreturn)) void kernel_file_start() { longjmp(started, 1); }

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- A pretend disk ----

#define DISK_SECTORS 16384
static uint8_t disk_data[DISK_SECTORS * SECTOR_SIZE];
static struct BlockMedia media;
static int writes;
static bool lose_writes;

static bool test_read(struct BlockDevice* d, uint64_t sector, void* data) { (void) d; memcpy(data, disk_data + sector * SECTOR_SIZE, SECTOR_SIZE); return true; }
static bool test_write(struct BlockDevice* d, uint64_t sector, const void* data) { (void) d; memcpy(disk_data + sector * SECTOR_SIZE, data, SECTOR_SIZE); return true; }
static bool test_flush(struct BlockDevice* d) { (void) d; return true; }

static UEFI_CALL Status io_read(struct BlockIo* self, uint32_t id, uint64_t block, uint64_t size, void* data) {
    CHECK(self->media == &media && id == media.id && size % media.block_size == 0 && size > 0);
    CHECK(block * media.block_size + size <= sizeof(disk_data));
    memcpy(data, disk_data + block * media.block_size, size);
    return 0;
}
static UEFI_CALL Status io_write(struct BlockIo* self, uint32_t id, uint64_t block, uint64_t size, const void* data) {
    CHECK(self->media == &media && id == media.id && size == media.block_size && !media.is_read_only);
    writes++;
    if (!lose_writes) memcpy(disk_data + block * media.block_size, data, size);
    return 0;
}
static UEFI_CALL Status io_flush(struct BlockIo* self) { (void) self; return 0; }
static struct BlockIo fake_io = { .media = &media, .read = io_read, .write = io_write, .flush = io_flush };

// ---- A pretend UEFI ----

static char printed[1000];
static bool is_exited, has_screen = true, is_kernel_place_used;
static int refuse_exit, address_trick;
static uint64_t map_key;

static UEFI_CALL Status output_string(struct TextOutput* self, const uint16_t* text) {
    (void) self;
    CHECK(!is_exited && text[1] == 0);
    size_t length = strlen(printed);
    if (length + 2 < sizeof(printed)) printed[length] = text[0], printed[length + 1] = 0;
    return 0;
}
static UEFI_CALL Status read_key(struct TextInput* self, uint16_t key[2]) { (void) self; key[0] = 0; key[1] = 'x'; return 0; }
static UEFI_CALL Status stall(uint64_t time) { (void) time; return 0; }
static UEFI_CALL Status watchdog(uint64_t a, uint64_t b, uint64_t c, void* d) { (void) b; (void) c; (void) d; CHECK(a == 0); return 0; }

static UEFI_CALL Status allocate_pages(int how, enum MemoryKind kind, uint64_t count, uint64_t* address) {
    CHECK(!is_exited && how == ALLOCATE_BELOW && *address == UINT32_MAX && (kind == MEMORY_LOADER_DATA || kind == MEMORY_LOADER_CODE));
    if (address_trick > 0) { // in the way of the kernel, so the loader must not use it
        *address = address_trick-- % 2 ? KERNEL_START + 0x1000 : KERNEL_START - 0x1000;
        if (*address < KERNEL_START && count == 1) *address = KERNEL_MOST_END - 0x1000;
        return 0;
    }
    void* memory = mmap(NULL, count * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    CHECK(memory != MAP_FAILED);
    *address = (uint64_t) memory;
    return 0;
}

#define PIECE 48 // bigger than what we know of
static const struct MemoryPiece pieces[] = {
    { MEMORY_BOOT_CODE, 0, 0, 1, 0 }, { MEMORY_FREE, 0x1000, 0, 0x9F, 0 }, { 0, 0xA0000, 0, 0x60, 0 },
    { MEMORY_FREE, 0x100000, 0, 0x100, 0 }, { MEMORY_BOOT_DATA, 0x200000, 0, 0x200, 0 }, { MEMORY_LOADER_DATA, 0x400000, 0, 0x7C00, 0 },
    { MEMORY_ACPI_TABLES, 0x8000000, 0, 16, 0 }, { MEMORY_ACPI_KEEP, 0x8010000, 0, 16, 0 }, { 5, 0x8020000, 0, 16, 0 },
    { MEMORY_FREE, 0x100000000, 0, 0x100000, 0 },
};
static UEFI_CALL Status get_memory_map(uint64_t* size, void* map_, uint64_t* key, uint64_t* piece, uint32_t* version) {
    uint64_t count = sizeof(pieces) / sizeof(pieces[0]);
    CHECK(!is_exited && *size >= count * PIECE);
    for (uint64_t i = 0; i < count; i++) {
        struct MemoryPiece one = pieces[i];
        if (i == 4 && is_kernel_place_used) one.kind = 6;
        memcpy((uint8_t*) map_ + i * PIECE, &one, sizeof(one));
    }
    *size = count * PIECE; *piece = PIECE; *version = 1; *key = ++map_key;
    return 0;
}
static UEFI_CALL Status exit_boot_services(Handle image, uint64_t key) {
    CHECK(image == (Handle) 77 && key == map_key);
    if (refuse_exit > 0) { refuse_exit--; map_key++; return 1ull << 63 | 2; }
    is_exited = true;
    return 0;
}

static struct ScreenMode modes[] = {
    { 0, 640, 480, 1, { 0 }, 640 }, { 0, 800, 600, 1, { 0 }, 800 }, { 0, 1920, 1080, 1, { 0 }, 2048 }, { 0, 1024, 768, 1, { 0 }, 1024 },
    { 0, 1280, 1024, 0, { 0 }, 1280 }, { 0, 1024, 768, 1, { 0 }, 1024 }, { 0, 7680, 4320, 1, { 0 }, 7680 }, { 0, 3840, 2160, 1, { 0 }, 3840 },
};
static struct ScreenState screen_state = { sizeof(modes) / sizeof(modes[0]), 1, &modes[1], sizeof(modes[0]), 0x80000000, 0 };
static UEFI_CALL Status query_mode(struct Screen* self, uint32_t mode, uint64_t* size, struct ScreenMode** info_) {
    (void) self; CHECK(mode < screen_state.num_modes);
    if (mode == 5) return 1ull << 63 | 7; // one that doesn't work
    *info_ = &modes[mode]; *size = sizeof(modes[0]);
    return 0;
}
static UEFI_CALL Status set_mode(struct Screen* self, uint32_t mode) { (void) self; screen_state.mode = mode; screen_state.info = &modes[mode]; return 0; }
static struct Screen fake_screen = { query_mode, set_mode, NULL, &screen_state };

static struct LoadedImage loaded_image = { .device = (Handle) 88 };
static UEFI_CALL Status handle_protocol(Handle handle, const struct Guid* guid, void** result) {
    *result = handle == (Handle) 77 ? (void*) &loaded_image : (void*) &fake_io;
    CHECK(handle == (Handle) 77 ? guid->a == 0x5B1B31A1 : handle == (Handle) 88 && guid->a == 0x964E5B21);
    return 0;
}
static UEFI_CALL Status locate_protocol(const struct Guid* guid, void* registration, void** result) {
    CHECK(guid->a == 0x9042A9DE && registration == NULL);
    *result = &fake_screen;
    return has_screen ? 0 : 1ull << 63 | 14;
}

static struct TextOutput output = { .output_string = output_string };
static struct TextInput input = { .read_key = read_key };
static struct BootServices services = { .allocate_pages = allocate_pages, .get_memory_map = get_memory_map, .handle_protocol = handle_protocol,
    .exit_boot_services = exit_boot_services, .stall = stall, .set_watchdog_timer = watchdog, .locate_protocol = locate_protocol };
static char acpi[36] = "RSD PTR new", old_acpi[20] = "RSD PTR old";
static const struct Table tables[] = { { { 1, 2, 3, { 4 } }, NULL }, { GUID_ACPI_OLD, old_acpi }, { GUID_ACPI_NEW, acpi } };
static struct SystemTable fake_system = { .input = &input, .output = &output, .boot = &services, .num_tables = 3, .tables = tables };

// ---- A pretend kernel ----

static uint8_t kernel[6000];

static uint32_t make_kernel(char mark) {
    static const char texts[] = "\0first_function\0second_function";
    struct ElfHeader header = { { 0x7F, 'E', 'L', 'F', 2, 1 }, 2, 0x3E, 1, 0x100010, 64, 5000, 0, 64, 56, 3, 64, 4, 0 };
    struct ElfPart parts[3] = { { 1, 5, 0x1000, 0x100000, 0x100000, 100, 100, 4096 }, { 4, 0, 0, 0, 0, 0, 0, 8 }, { 1, 6, 0x1064, 0x101000, 0x101000, 50, 0x200000, 4096 } };
    struct ElfSection sections[4] = { { 0 }, { 0, 1, 6, 0x100000, 0x1000, 100, { 0 } }, { 0, 2, 0, 0, 4400, 72, { 3, 8, 24 } }, { 0, 3, 0, 0, 4500, sizeof(texts), { 0 } } };
    struct Symbol symbols[3] = { { 0 }, { 1, 2, 0, 1, 0x100000, 16 }, { 16, 2, 0, 1, 0x100010, 16 } };

    memset(kernel, mark, sizeof(kernel));
    memcpy(kernel, &header, sizeof(header));
    memcpy(kernel + 64, parts, sizeof(parts));
    memcpy(kernel + 5000, sections, sizeof(sections));
    memcpy(kernel + 4400, symbols, sizeof(symbols));
    memcpy(kernel + 4500, texts, sizeof(texts));
    return 5000 + sizeof(sections);
}

static struct FatVolume files;
static struct BlockDevice test_disk = { .num_sectors = DISK_SECTORS, .read = test_read, .write = test_write, .flush = test_flush };

static void write_file(const char* path, const void* data, uint32_t size) {
    struct FatEntry old;
    if (fat_find(&files, path, &old) == FAT_OK) CHECK(fat_remove(&files, &old) == FAT_OK);
    CHECK(fat_write_whole(&files, path, data, size) == FAT_OK);
}

static void make_disk() {
    CHECK(fat_format(&test_disk, 0, DISK_SECTORS) && fat_mount(&files, &test_disk, 0, DISK_SECTORS));
    CHECK(fat_make_folder(&files, "/boot") == FAT_OK);
}

static void make_disc() {
    make_disk();
    CHECK(fat_make_folder(&files, "/boot/install") == FAT_OK && fat_make_folder(&files, "/boot/programs") == FAT_OK);
    CHECK(fat_make_folder(&files, "/EFI") == FAT_OK && fat_make_folder(&files, "/EFI/BOOT") == FAT_OK);
    write_file("/boot/kernel.bin", kernel, make_kernel('k'));
    write_file("/boot/install/boot.img", "boot", 4);
    write_file("/boot/install/core.img", "core", 4);
    write_file("/boot/install/disk.cfg", "config", 6);
    write_file("/EFI/BOOT/BOOTX64.EFI", "loader", 6);
    write_file("/boot/programs/hello", "program 1", 9);
    write_file("/boot/programs/a long program name", "program 2", 9);
}

static void make_installed(struct BootState state) {
    make_disk();
    write_file("/boot/disk.id", "12345678901234567890123456789012", 32);
    write_file("/boot/kernel.a", kernel, make_kernel('a'));
    write_file("/boot/kernel.b", kernel, make_kernel('b'));
    CHECK(boot_state_write(&files, &state) == FAT_OK);
}

// Run the loader. True if it started the kernel.
static bool run() {
    is_exited = false;
    printed[0] = '\0';
    writes = 0;
    length = 8;
    num_sizes = 0;
    memory_kind = 0;
    cache_sectors = 0;
    screen_state.mode = 1;
    screen_state.info = &modes[1];
    info = 0;
    if (setjmp(started)) {
        boot_info_init(info_address());
        CHECK(is_exited);
        return true;
    }
    CHECK(loader_main((Handle) 77, &fake_system) >> 63 && !is_exited && strstr(printed, "can't start") != NULL);
    return false;
}

static uint64_t ram[10][2];
static int num_ram;
static void note_ram(uint64_t start, uint64_t end) { ram[num_ram][0] = start; ram[num_ram++][1] = end; }

static bool has_file(const char* name, const void* data, uint32_t size) {
    struct BootFile file;
    return boot_info_find_file(name, &file) && file.size == size && memcmp(file.data, data, size) == 0;
}

static void check_kernel(char mark) {
    uint64_t offset;
    CHECK(copies[0].to == 0x100000 && copies[0].size == 100 && copies[0].memory_size == 100 && copies[1].to == 0x101000);
    CHECK(copies[1].size == 50 && copies[1].memory_size == 0x200000 && copies[2].memory_size == 0 && entry == 0x100010);
    CHECK(*(char*) (uint64_t) copies[0].from == mark && *(char*) (uint64_t) copies[1].from == mark);
    CHECK(strcmp(boot_info_find_function(0x100005, &offset), "first_function") == 0 && offset == 5);
    CHECK(strcmp(boot_info_find_function(0x100010, &offset), "second_function") == 0 && offset == 0);
}

static void test_disc() {
    struct Graphics graphics;
    uint32_t sizes_[GRAPHICS_MOST_SIZES];
    struct BootFile file;
    const char* name;
    uint32_t index = 0;

    make_disc();
    media.is_read_only = true;
    for (media.block_size = 512; media.block_size <= 4096; media.block_size *= 2) {
        media.last_block = sizeof(disk_data) / media.block_size - 1;
        address_trick = 4;
        refuse_exit = 2;
        CHECK(run());
    }
    check_kernel('k');
    CHECK(!boot_info_has_option("installed") && writes == 0);
    CHECK(has_file("kernel.bin", kernel, make_kernel('k')) && has_file("boot.img", "boot", 4) && has_file("core.img", "core", 4));
    CHECK(has_file("disk.cfg", "config", 6) && has_file("loader.efi", "loader", 6) && !boot_info_find_file("disk.id", &file));
    CHECK(boot_info_next_program(&index, &name, &file) && strcmp(name, "hello") == 0 && memcmp(file.data, "program 1", 9) == 0);
    CHECK(boot_info_next_program(&index, &name, &file) && strcmp(name, "a long program name") == 0 && file.size == 9);
    CHECK(!boot_info_next_program(&index, &name, &file));
    CHECK(memcmp(boot_info_acpi(), acpi, sizeof(acpi)) == 0);

    // what belongs together became one, and the rest isn't RAM
    num_ram = 0;
    boot_info_each_ram(note_ram);
    CHECK(num_ram == 3 && ram[0][0] == 0 && ram[0][1] == 0xA0000 && ram[1][0] == 0x100000 && ram[1][1] == 0x8000000);
    CHECK(ram[2][0] == 0x100000000 && ram[2][1] == 0x200000000);

    // UEFI uses 800 x 600, and the other way of showing red and blue doesn't count
    CHECK(boot_info_get_screen(&graphics) && graphics.width == 800 && graphics.height == 600 && graphics.memory == (uint32_t*) 0x80000000);
    CHECK(boot_info_get_screen_sizes(sizes_) == 4 && sizes_[0] == (800 | 600 << 16) && sizes_[1] == (1024 | 768 << 16));
    CHECK(sizes_[2] == (1920 | 1080 << 16) && sizes_[3] == (3840 | 2160u << 16));
}

static void check_slot(struct BootState state, char slot, bool is_trial) {
    make_installed(state);
    CHECK(run());
    check_kernel(slot);
    CHECK(boot_info_has_option("installed") && boot_info_has_option(slot == 'a' ? "kernel.a" : "kernel.b") && boot_info_has_option("trial") == is_trial);
    CHECK(!boot_info_has_option(slot == 'a' ? "kernel.b" : "kernel.a") && has_file("disk.id", "12345678901234567890123456789012", 32));
}

static void remove_file(const char* path) {
    struct FatEntry entry_;
    CHECK(fat_find(&files, path, &entry_) == FAT_OK && fat_remove(&files, &entry_) == FAT_OK);
}

static void test_installed() {
    struct BootState state;
    struct Graphics graphics;

    media.is_read_only = false;
    for (media.block_size = 512; media.block_size <= 4096; media.block_size *= 8) {
        media.last_block = sizeof(disk_data) / media.block_size - 1;
        check_slot((struct BootState) { .good = 'a' }, 'a', false);
        check_slot((struct BootState) { .good = 'b' }, 'b', false);
        CHECK(writes == 0);

        // a new one is tried once, and only that is forgotten
        check_slot((struct BootState) { .good = 'a', .try = 'b', .new_number = 9 }, 'b', true);
        CHECK(writes == 1 && fat_mount(&files, &test_disk, 0, DISK_SECTORS));
        CHECK(boot_state_read(&files, &state) == FAT_OK && state.good == 'a' && state.try == 0 && state.new_number == 9);
        CHECK(run());
        check_kernel('a');
        CHECK(!boot_info_has_option("trial"));
    }

    media.block_size = 512;
    media.last_block = DISK_SECTORS - 1;

    // if that can't be written down, it could go on forever
    lose_writes = true;
    check_slot((struct BootState) { .good = 'a', .try = 'b', .new_number = 9 }, 'a', false);
    lose_writes = false;
    media.is_read_only = true;
    check_slot((struct BootState) { .good = 'b', .try = 'a', .new_number = 9 }, 'b', false);
    media.is_read_only = false;

    // damaged or missing
    make_installed((struct BootState) { .good = 'a', .try = 'b', .new_number = 9 });
    remove_file("/boot/kernel.b");
    CHECK(run() && boot_info_has_option("kernel.a") && !boot_info_has_option("trial"));
    check_kernel('a');
    make_installed((struct BootState) { .good = 'a' });
    write_file("/boot/kernel.a", "no kernel", 9);
    CHECK(run() && boot_info_has_option("kernel.b"));
    check_kernel('b');
    write_file("/boot/kernel.b", "no kernel", 9);
    CHECK(!run() && strstr(printed, "both kernels") != NULL);
    make_installed((struct BootState) { .good = 'b' });
    remove_file("/boot/kernel.a");
    struct FatEntry damaged;
    CHECK(fat_find(&files, "/boot/state.env", &damaged) == FAT_OK && fat_rewrite_sector(&files, &damaged, kernel) == FAT_OK);
    CHECK(run());
    check_kernel('b');

    // the size that someone chose
    write_file("/boot/screen.txt", "1920x1080\n", 10);
    CHECK(run() && boot_info_get_screen(&graphics) && graphics.width == 1920 && graphics.height == 1080 && graphics.row_length == 2048);
    write_file("/boot/screen.txt", "1234x1080\n", 10); // another screen now
    CHECK(run() && boot_info_get_screen(&graphics) && graphics.width == 800);
    write_file("/boot/screen.txt", "1920 x 1080", 11);
    CHECK(run() && boot_info_get_screen(&graphics) && graphics.width == 800);
    for (int i = 3; i >= 0; i -= 3) { // again, over the last one
        uint32_t size = modes[i].width | modes[i].height << 16;
        CHECK(screen_size_write(&files, size) == FAT_OK && screen_size_read(&files) == size);
        CHECK(run() && boot_info_get_screen(&graphics) && graphics.width == modes[i].width);
    }
    CHECK(screen_size_write(&files, 3840 | 2160u << 16) == FAT_OK && screen_size_read(&files) == (3840 | 2160u << 16));
}

// Nothing in a damaged kernel may make the loader read or copy from somewhere else.
static void test_damaged_kernels() {
    uint32_t size = make_kernel('k');
    uint8_t* copy = malloc(size);

    srand(1);
    for (int i = 0; i < 200000; i++) {
        uint32_t used = rand() % 10 ? size : rand() % size;
        uint8_t* exact = i % 100 == 0 ? malloc(used) : copy; // to notice reading too far
        memcpy(exact, kernel, used);
        for (int j = rand() % 4; j >= 0; j--) {
            int place = rand() % 3 ? rand() % 232 : 5000 + rand() % 256;
            if ((uint32_t) place < used) exact[place] = rand() % 2 ? rand() : 0xFF;
        }
        struct LoadedFile file = { exact, used };
        length = 8;
        if (kernel_file_read(&file)) {
            for (struct Copy* one = copies; one->memory_size != 0; one++) {
                CHECK(one->size <= one->memory_size && one->to >= KERNEL_START && (uint64_t) one->to + one->memory_size <= KERNEL_MOST_END);
                CHECK(one->from - (uint32_t) (uint64_t) exact <= used && one->from - (uint32_t) (uint64_t) exact + (uint64_t) one->size <= used);
            }
        }
        if (exact != copy) free(exact);
    }
    free(copy);
}

static void test_problems() {
    media.is_read_only = true;
    media.block_size = 512;
    media.last_block = DISK_SECTORS - 1;
    make_disc();
    has_screen = false;
    CHECK(!run() && strstr(printed, "screen") != NULL);
    has_screen = true;
    is_kernel_place_used = true;
    CHECK(!run() && strstr(printed, "memory where the kernel") != NULL);
    is_kernel_place_used = false;
    refuse_exit = 1000;
    CHECK(!run() && strstr(printed, "stop") != NULL);
    refuse_exit = 0;
    remove_file("/boot/install/core.img");
    CHECK(!run() && strstr(printed, "file") != NULL);
    memset(disk_data, 0, sizeof(disk_data));
    CHECK(!run() && strstr(printed, "disk can't be read") != NULL);
}

int main() {
    test_disc();
    test_installed();
    test_damaged_kernels();
    test_problems();
    printf("uefi: all tests passed\n");
    return 0;
}
