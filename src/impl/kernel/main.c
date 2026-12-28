#include "boot_info.h"
#include "crash.h"
#include "drives.h"
#include "e1000.h"
#include "gdt.h"
#include "installer.h"
#include "interrupts.h"
#include "keyboard.h"
#include "layout.h"
#include "net.h"
#include "pages.h"
#include "paging.h"
#include "print.h"
#include "program.h"
#include "shell.h"
#include "timer.h"
#include "user_mode.h"

// Find the disk Folf-OS was installed to, or use memory if it isn't readable.
static struct Drive* find_installed_drive() {
    struct FatEntry entry;

    for (int i = 1; i < drives_count(); i++) {
        if (fat_find(&drives_get(i)->volume, "/boot/kernel.bin", &entry) == FAT_OK) {
            return drives_get(i);
        }
    }

    return drives_get(0);
}

// Find out which memory is free.
static void find_memory() {
    pages_init();
    boot_info_each_ram(pages_add);
    boot_info_each_used(pages_take);
    pages_take((uint64_t) kernel_start, (uint64_t) kernel_end);

    if (pages_available() == 0) {
        crash("GRUB did not say how much memory there is");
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
    print_clear();
    print_set_color(PRINT_COLOR_YELLOW, PRINT_COLOR_BLACK);
    print_str("Welcome to the Furry OS 64bit kernel\n");
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);

    boot_info_init(boot_info_address);
    gdt_init();
    interrupts_init();
    crash_init();
    user_mode_init();
    paging_protect_kernel();
    find_memory();
    keyboard_init();
    timer_init();
    interrupts_enable();
    drives_init();
    net_init(e1000_find());
    keyboard_set_idle(net_poll); // answer the network while waiting for keys

    struct Drive* start = drives_get(0);
    if (boot_info_has_option("installed")) {
        start = find_installed_drive();
    } else {
        boot_menu();
        program_copy_all(&drives_get(0)->volume);
    }

    print_str("\nType help for a list of commands.\n\n");
    shell_run(start);
}
