#include "paging.h"
#include "crash.h"
#include "layout.h"

#include <stdint.h>

#define PAGE_SIZE 4096
#define LARGE_PAGE_SIZE 0x200000
#define PAGE_PRESENT (1 << 0)
#define PAGE_WRITABLE (1 << 1)
#define PAGE_LARGE (1 << 7)

// How memory is cached is a number from 0 to 7, and this list says what each
// means. We change number 1, which is for the screen.
#define CACHE_LIST 0x277
#define CACHE_LIST_WITH_SCREEN 0x0007040600070106ull // 01 is "write combining"
#define PAGE_CACHE_1 (1 << 3)
#define ADDRESS_MASK 0x000FFFFFFFFFF000

// main.asm uses 2 MB pages. To change a single 4 KB page, its large page is
// first split into 512 small ones, listed in one of these tables.
#define NUM_TABLES 6
static uint64_t tables[NUM_TABLES][512] __attribute__((aligned(PAGE_SIZE)));
static int num_tables = 0;

static uint64_t* get_page(uint64_t address) {
    uint64_t* large = &page_table_l2[address / LARGE_PAGE_SIZE];

    if (*large & PAGE_LARGE) {
        if (num_tables == NUM_TABLES) {
            crash("The kernel is too big for paging.c; raise NUM_TABLES");
        }

        uint64_t* table = tables[num_tables++];
        for (uint64_t i = 0; i < 512; i++) {
            table[i] = (address / LARGE_PAGE_SIZE * LARGE_PAGE_SIZE + i * PAGE_SIZE) | PAGE_PRESENT | PAGE_WRITABLE;
        }
        *large = (uint64_t) table | PAGE_PRESENT | PAGE_WRITABLE;
    }

    uint64_t* table = (uint64_t*) (*large & ADDRESS_MASK);
    return &table[address / PAGE_SIZE % 512];
}

// Make the CPU forget the old pages.
static void reload_pages() {
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

void paging_forbid_page(uint64_t address) {
    *get_page(address) = 0;
    reload_pages();
}

void paging_init_processor() {
    // Without this setting, the kernel may write to read-only pages.
    uint64_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0 | 1 << 16));

    uint32_t a = 1, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (d & (1 << 16)) {
        __asm__ volatile ("wrmsr" : : "c"(CACHE_LIST), "a"((uint32_t) CACHE_LIST_WITH_SCREEN), "d"((uint32_t) (CACHE_LIST_WITH_SCREEN >> 32)));
    }
}

void paging_speed_up_screen(uint64_t address, uint64_t size) {
    for (uint64_t page = address / LARGE_PAGE_SIZE; page <= (address + size - 1) / LARGE_PAGE_SIZE; page++) {
        if (page_table_l2[page] & PAGE_LARGE) {
            page_table_l2[page] = page * LARGE_PAGE_SIZE | PAGE_PRESENT | PAGE_WRITABLE | PAGE_LARGE | PAGE_CACHE_1;
        }
    }
    reload_pages();
}

void paging_protect_kernel() {
    *get_page(0) = 0;
    *get_page((uint64_t) stack_guard) = 0;

    for (uint64_t address = (uint64_t) kernel_start; address < (uint64_t) read_only_end; address += PAGE_SIZE) {
        *get_page(address) &= ~(uint64_t) PAGE_WRITABLE;
    }

    paging_init_processor();
    reload_pages();
}
