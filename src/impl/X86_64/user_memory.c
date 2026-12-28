#include "user_memory.h"
#include "pages.h"
#include "processors.h"
#include "string.h"

#define PAGE_PRESENT (1ull << 0)
#define PAGE_WRITABLE (1ull << 1)
#define PAGE_USER (1ull << 2)
#define PAGE_NO_RUN (1ull << 63)
#define ADDRESS_MASK 0x000FFFFFFFFFF000ull

#define TABLE_SIZE 512
#define USER_SLOT (USER_START >> 39) // each place in the top table is 512 GB
#define EFER 0xC0000080
#define EFER_NO_RUN (1 << 11)

static bool has_no_run = false;

// Make the CPU forget pages it remembered.
static void reload_pages() {
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

void user_memory_init_processor() {
    uint32_t a = 0x80000001, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));

    if (d & (1 << 20)) {
        uint32_t low, high;
        __asm__ volatile ("rdmsr" : "=a"(low), "=d"(high) : "c"(EFER));
        __asm__ volatile ("wrmsr" : : "a"(low | EFER_NO_RUN), "d"(high), "c"(EFER));
        has_no_run = true;
    }
}

void user_memory_create() {
    processors_page_table()[USER_SLOT] = 0;
}

// Free a table and everything in it. Level 0 is a page of the program itself.
static void free_table(uint64_t entry, int level) {
    uint64_t* table = (uint64_t*) (entry & ADDRESS_MASK);

    for (int i = 0; level > 0 && i < TABLE_SIZE; i++) {
        if (table[i] & PAGE_PRESENT) {
            free_table(table[i], level - 1);
        }
    }

    pages_free(table, 1);
}

void user_memory_destroy() {
    uint64_t entry = processors_page_table()[USER_SLOT];

    processors_page_table()[USER_SLOT] = 0;
    reload_pages();
    if (entry & PAGE_PRESENT) {
        free_table(entry, 3);
    }
}

uint64_t user_memory_switch(uint64_t memory) {
    uint64_t old = processors_page_table()[USER_SLOT];

    if (memory != old) {
        processors_page_table()[USER_SLOT] = memory;
        reload_pages();
    }

    return old;
}

// Find the entry for a page. Missing tables are made if asked, otherwise the
// result is NULL.
static uint64_t* find_page(uint64_t address, bool make_tables) {
    uint64_t* entry = &processors_page_table()[address >> 39 & (TABLE_SIZE - 1)];

    for (int shift = 30; shift >= 12; shift -= 9) {
        if (!(*entry & PAGE_PRESENT)) {
            uint64_t* table = make_tables ? pages_alloc(1) : NULL;

            if (table == NULL) {
                return NULL;
            }
            memset(table, 0, PAGE_SIZE);
            *entry = (uint64_t) table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        }
        entry = (uint64_t*) (*entry & ADDRESS_MASK) + (address >> shift & (TABLE_SIZE - 1));
    }

    return entry;
}

static bool is_user_address(uint64_t address) {
    return address >= USER_START && address < USER_STACK_END;
}

uint8_t* user_memory_add_page(uint64_t address, bool can_write, bool can_run) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL) {
        return NULL;
    }

    if (!(*entry & PAGE_PRESENT)) {
        void* page = pages_alloc(1);

        if (page == NULL) {
            return NULL;
        }
        memset(page, 0, PAGE_SIZE);
        *entry = (uint64_t) page | PAGE_PRESENT | PAGE_USER | (has_no_run ? PAGE_NO_RUN : 0);
    }

    if (can_write) {
        *entry |= PAGE_WRITABLE;
    }
    if (can_run) {
        *entry &= ~PAGE_NO_RUN;
    }

    return (uint8_t*) (*entry & ADDRESS_MASK);
}

bool user_memory_check(uint64_t address, uint64_t size, bool can_write) {
    if (size == 0) {
        return true;
    }
    if (!is_user_address(address) || size > USER_STACK_END - address) {
        return false;
    }

    for (uint64_t page = address / PAGE_SIZE; page <= (address + size - 1) / PAGE_SIZE; page++) {
        uint64_t* entry = find_page(page * PAGE_SIZE, false);

        if (entry == NULL || !(*entry & PAGE_PRESENT) || (can_write && !(*entry & PAGE_WRITABLE))) {
            return false;
        }
    }

    return true;
}

bool user_memory_copy_text(uint64_t address, char* text, size_t size) {
    for (size_t i = 0; i < size; i++) {
        // check each page once
        if ((i == 0 || (address + i) % PAGE_SIZE == 0) && !user_memory_check(address + i, 1, false)) {
            return false;
        }

        text[i] = *(const char*) (address + i);
        if (text[i] == '\0') {
            return true;
        }
    }

    return false;
}
