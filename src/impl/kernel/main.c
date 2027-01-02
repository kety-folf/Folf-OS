#include "console.h"
#include "accounts.h"
#include "boot_info.h"
#include "clean_drives.h"
#include "clock.h"
#include "crash.h"
#include "drives.h"
#include "fat.h"
#include "file_date.h"
#include "gdt.h"
#include "installer.h"
#include "interrupts.h"
#include "keyboard.h"
#include "layout.h"
#include "login.h"
#include "net.h"
#include "network_drivers.h"
#include "firewall.h"
#include "network_setup.h"
#include "pages.h"
#include "paging.h"
#include "permissions.h"
#include "power.h"
#include "print.h"
#include "processors.h"
#include "program.h"
#include "screen_size.h"
#include "services.h"
#include "shell.h"
#include "sound.h"
#include "startup_check.h"
#include "startup_drive.h"
#include "string.h"
#include "swap.h"
#include "system_update.h"
#include "tasks.h"
#include "timer.h"
#include "usb.h"
#include "user_memory.h"
#include "user_mode.h"
#include "version.h"

#define TIME_FOR_DISKS 8000 // ms

// Without its disk or accounts, Folf-OS can't tell who may do what.
static void run_installed() {
    struct BootFile id = { .size = 0 };
    struct Drive* startup = NULL;
    struct Drive* drive = NULL;
    uint64_t start = timer_ms();

    // some disks with USB need a while
    boot_info_find_file("disk.id", &id);
    while (!startup_drive_find(&id, &startup, &drive) && timer_ms() - start < TIME_FOR_DISKS) {
        timer_rest();
    }

    if (drive != NULL) {
        startup_check(startup);
    }
    if (drive != NULL && drive != startup) {
        startup_check(drive);
    }
    const char* problem = drive != NULL ? accounts_load(&drive->volume) : "can't find the disk Folf-OS started from";

    if (problem != NULL) {
        print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
        print_str("\nFolf-OS can't start: ");
        print_str(problem);
        print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
        print_str("\nTo get your files, start from the boot disc and choose portable.\n");
        print_str("Press any key to restart. ");
        keyboard_read_char();
        power_reboot();
    }

    if (startup != drive) {
        drives_hide(startup); // nobody should change it by mistake
    }
    clean_drives_start();
    swap_start(drive);
    screen_size_start(&startup->volume);
    network_setup_start(&startup->volume);
    firewall_start(&startup->volume);
    system_update_started(startup);
    services_begin(drive);
    while (1) {
        login_run(drive);
        system_update_works();
        print_str("\nType help for a list of commands.\n\n");
        shell_run(drive);
        print_clear();
    }
}

// Things to do while waiting for keys
static void idle() {
    net_poll(); // answer the network
    shell_idle();
}

static uint64_t memory_end = 0;

static void find_end(uint64_t start, uint64_t end) {
    end = end < PAGING_MOST_MEMORY ? end : PAGING_MOST_MEMORY;
    if (start < end && end > memory_end) {
        memory_end = end;
    }
}

static void add_high_memory(uint64_t start, uint64_t end) {
    paging_add_memory(start, end < memory_end ? end : memory_end);
}

// Find out which memory is free. What is above 3 GB needs some of the rest first.
static void find_memory() {
    pages_init();
    boot_info_each_ram(pages_add);
    boot_info_each_used(pages_take);
    pages_take((uint64_t) kernel_start, (uint64_t) kernel_end);

    if (pages_available() == 0) {
        crash("GRUB did not say how much memory there is");
    }

    user_memory_keep_low();
    boot_info_move(); // programs could cover the place where GRUB put it

    boot_info_each_ram(find_end);
    if (memory_end > PAGES_FIRST_END && pages_grow(memory_end)) {
        boot_info_each_ram(add_high_memory);
        boot_info_each_used(pages_take);
    }
}

static void boot_menu() {
    while (1) {
        print_str("\n1) Run portable (files are lost at shutdown)\n");
        print_str("2) Install to a disk\n");
        print_str("Press 1 or 2: ");

        char key;
        do {
            key = keyboard_read_char();
        } while (key != '1' && key != '2');
        print_char(key);
        print_newline();

        if (key == '1') {
            return;
        }
        installer_run();
        drives_init();
    }
}

void kernel_main(uint64_t boot_info_address) {
    boot_info_init(boot_info_address);
    console_init();
    print_clear();
    print_set_color(PRINT_COLOR_YELLOW, PRINT_COLOR_BLACK);
    print_str("Welcome to the Furry OS 64bit kernel\n");
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
    print_str(SYSTEM_TEXT "\n");

    gdt_init();
    interrupts_init();
    crash_init();
    user_mode_init();
    user_memory_init_processor();
    paging_protect_kernel();
    find_memory();
    tasks_init();
    keyboard_init();
    timer_init();
    interrupts_enable();
    clock_init();
    fat_use_clock(file_date_now);
    fat_use_owner(permissions_get_owner);
    processors_start();
    drives_init();
    net_init(NULL);
    network_drivers_start();
    usb_start();
    sound_start();
    keyboard_set_idle(idle);
    if (!keyboard_exists()) {
        print_str("\nNo keyboard was found. You can plug in one with USB now.\n");
    }

    if (boot_info_has_option("installed")) {
        run_installed();
    }

    boot_menu();
    clean_drives_start();
    program_copy_all(&drives_get(0)->volume);
    permissions_set_user(NULL, "", true);
    print_str("\nType help for a list of commands.\n\n");
    shell_run(drives_get(0));
}
