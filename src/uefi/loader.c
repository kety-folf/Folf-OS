#include "boot_state.h"
#include "disk.h"
#include "fat.h"
#include "graphics.h"
#include "info.h"
#include "installer.h"
#include "kernel_file.h"
#include "memory_map.h"
#include "screen_size.h"
#include "string.h"
#include "uefi.h"

// Starts Folf-OS on computers with UEFI, where it does the job of GRUB. The kernel
// can't see the difference, except for the screen: UEFI has no text mode.
//
// On an installed disk, it chooses the kernel like installed.cfg does for GRUB. On the
// boot disc, it loads the same files as grub.cfg.

#define PROGRAM_FOLDER "/boot/programs/"
#define SCREEN_BEST_WIDTH 1024
#define SCREEN_BEST_HEIGHT 768
#define SCREEN_MOST_NORMAL_HEIGHT 1200 // letters are too small on a bigger one

static struct SystemTable* uefi;
static struct FatVolume volume;

// ---- Messages ----

static void print(const char* text) {
    uint16_t character[2] = { 0, 0 };

    while (*text != '\0') {
        character[0] = (uint8_t) *text++;
        uefi->output->output_string(uefi->output, character);
    }
}

// Returns to UEFI, which then tries something else or shows its menu.
static Status fail(const char* problem) {
    uint16_t key[2];

    print("\r\nFolf-OS can't start: ");
    print(problem);
    print(".\r\nPress any key. ");
    for (int i = 0; i < 600 && uefi->input->read_key(uefi->input, key) != 0; i++) {
        uefi->boot->stall(100000);
    }
    return 1ull << 63 | 1; // "load error"
}

// ---- Files ----

static bool load_file(const char* path, struct LoadedFile* loaded) {
    struct FatEntry entry;
    struct FatFile file;
    uint8_t data[SECTOR_SIZE];
    uint32_t length;
    uint32_t done = 0;

    if (fat_find(&volume, path, &entry) != FAT_OK || entry.is_folder) {
        return false;
    }
    uint8_t* memory = memory_take(entry.size);
    if (memory == NULL) {
        return false;
    }
    fat_open(&volume, &entry, &file);
    do {
        if (fat_read(&file, data, &length) != FAT_OK || length > entry.size - done) {
            return false;
        }
        memcpy(memory + done, data, length);
        done += length;
    } while (length > 0);

    loaded->data = memory;
    loaded->size = done;
    return done == entry.size;
}

static bool add_file(const char* path, const char* name) {
    struct LoadedFile file;

    return load_file(path, &file) && info_add_file(&file, name);
}

static bool add_programs() {
    struct FatEntry folder;
    struct FatEntry entry;
    uint32_t index = 0;
    enum FatResult result = fat_find(&volume, PROGRAM_FOLDER, &folder);

    if (result != FAT_OK) {
        return false;
    }
    while ((result = fat_next_entry(&volume, folder.cluster, &index, &entry)) == FAT_OK) {
        char path[sizeof(PROGRAM_FOLDER) + FAT_NAME_SIZE] = PROGRAM_FOLDER;

        memcpy(path + strlen(PROGRAM_FOLDER), entry.name, strlen(entry.name) + 1);
        if (!entry.is_folder && !add_file(path, path)) {
            return false;
        }
    }
    return result == FAT_NOT_FOUND;
}

// ---- Which kernel ----

static bool load_kernel(const char* path) {
    struct LoadedFile file;

    return load_file(path, &file) && kernel_file_read(&file);
}

// Everything that is needed to run from the boot disc, and to install.
static const char* load_disc() {
    if (!load_kernel("/boot/kernel.bin")) {
        return "the kernel is missing or damaged";
    }
    info_add_options("");
    if (!add_file("/boot/kernel.bin", "kernel.bin") || !add_file("/boot/install/boot.img", "boot.img")
        || !add_file("/boot/install/core.img", "core.img") || !add_file("/boot/install/disk.cfg", "disk.cfg")
        || !add_file("/EFI/BOOT/BOOTX64.EFI", "loader.efi") || !add_programs()) {
        return "a file can't be read, or there is not enough memory";
    }
    return NULL;
}

// The same as in installed.cfg: a new kernel is only tried once. That is written down
// before it starts, so that the next start uses the old one if this one doesn't work.
static const char* load_installed() {
    struct BootState state = { .good = 'a' };
    enum FatResult result = boot_state_read(&volume, &state);
    char slot = result == FAT_OK ? state.good : 'a';
    bool is_trial = false;

    if (result == FAT_OK && state.try != 0) {
        char new = state.try;

        state.try = 0;
        if (boot_state_write(&volume, &state) == FAT_OK && boot_state_read(&volume, &state) == FAT_OK && state.try == 0) {
            slot = new;
            is_trial = true;
        }
    }
    if (!load_kernel(boot_slot_path(slot))) {
        // damaged or missing, so use the other one
        slot = boot_slot_other(slot);
        is_trial = false;
        if (!load_kernel(boot_slot_path(slot))) {
            return "both kernels are missing or damaged";
        }
    }

    info_add_options(slot == 'a' ? (is_trial ? "installed kernel.a trial" : "installed kernel.a")
        : is_trial ? "installed kernel.b trial" : "installed kernel.b");
    return add_file(DISK_ID_PATH, "disk.id") ? NULL : "a file is missing";
}

// ---- The screen ----

static bool is_usable(const struct ScreenMode* mode) {
    return mode->pixels == PIXELS_BLUE_FIRST && mode->width >= 640 && mode->height >= 480
        && mode->width <= GRAPHICS_MAX_WIDTH && mode->height <= GRAPHICS_MAX_HEIGHT;
}

// Lower is better: what someone chose, then what UEFI uses, because that fits the screen.
static uint32_t rate(const struct ScreenMode* mode, bool is_current, uint32_t wanted) {
    if ((mode->width | mode->height << 16) == wanted) {
        return 0;
    }
    if (mode->width < 800 || mode->height < 600) {
        return UINT32_MAX - mode->width * mode->height; // only without anything else
    }
    if (is_current && mode->height <= SCREEN_MOST_NORMAL_HEIGHT) {
        return 1;
    }
    return mode->width == SCREEN_BEST_WIDTH && mode->height == SCREEN_BEST_HEIGHT ? 2 : mode->width * mode->height;
}

static bool choose_screen(uint32_t wanted) {
    static const struct Guid guid = GUID_GRAPHICS;
    struct Screen* screen;
    uint32_t best = UINT32_MAX;
    uint32_t best_rating = UINT32_MAX;

    if (uefi->boot->locate_protocol(&guid, NULL, (void**) &screen) != 0) {
        return false;
    }
    for (uint32_t i = 0; i < screen->state->num_modes; i++) {
        struct ScreenMode* mode;
        uint64_t size;

        if (screen->query_mode(screen, i, &size, &mode) != 0 || !is_usable(mode)) {
            continue;
        }
        if (mode->width >= 800 && mode->height >= 600) {
            info_add_screen_size(mode->width | mode->height << 16);
        }
        uint32_t rating = rate(mode, i == screen->state->mode, wanted);
        if (rating < best_rating) {
            best = i;
            best_rating = rating;
        }
    }
    if (best != UINT32_MAX && best != screen->state->mode) {
        screen->set_mode(screen, best); // if it doesn't work, the old one may still be good
    }

    const struct ScreenMode* now = screen->state->info;
    if (!is_usable(now) || screen->state->address == 0) {
        return false;
    }
    info_add_screen(screen->state->address, now->width, now->height, now->row_length);
    return true;
}

// ---- The start ----

static bool is_same_guid(const struct Guid* a, const struct Guid* b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}

static void add_acpi() {
    static const struct Guid new_guid = GUID_ACPI_NEW;
    static const struct Guid old_guid = GUID_ACPI_OLD;

    for (uint64_t i = 0; i < uefi->num_tables; i++) {
        if (is_same_guid(&uefi->tables[i].guid, &new_guid)) {
            info_add_acpi(uefi->tables[i].data, true);
        } else if (is_same_guid(&uefi->tables[i].guid, &old_guid)) {
            info_add_acpi(uefi->tables[i].data, false);
        }
    }
}

UEFI_CALL Status loader_main(Handle image, struct SystemTable* system) {
    struct FatEntry entry;
    const char* problem;

    uefi = system;
    uefi->boot->set_watchdog_timer(0, 0, 0, NULL);
    print("Starting Folf-OS...\r\n");
    memory_init(uefi->boot);
    if (!info_start() || !kernel_file_init()) {
        return fail("there is not enough memory below 4 GB");
    }
    if (!disk_open(uefi->boot, image, &volume)) {
        return fail("the disk can't be read");
    }

    bool is_installed = fat_find(&volume, DISK_ID_PATH, &entry) == FAT_OK;
    problem = is_installed ? load_installed() : load_disc();
    if (problem != NULL) {
        return fail(problem);
    }
    add_acpi();
    if (!kernel_file_has_room()) {
        return fail("UEFI itself uses the memory where the kernel has to be");
    }
    if (!choose_screen(is_installed ? screen_size_read(&volume) : 0)) {
        return fail("the screen has no mode that Folf-OS can use");
    }
    info_finish_screen();

    // nothing of UEFI works after this
    if (!memory_end_uefi(image)) {
        return fail("UEFI doesn't want to stop");
    }
    kernel_file_start();
}
