#include "user_memory.h"
#include "pages.h"
#include "processors.h"
#include "program.h"
#include "string.h"
#include "tasks.h"

#define PAGE_PRESENT (1ull << 0)
#define PAGE_WRITABLE (1ull << 1)
#define PAGE_USER (1ull << 2)
#define PAGE_KEPT_FREE (1ull << 9) // the CPU ignores this; there is no page
#define PAGE_LEAVING (1ull << 10) // ignored too: taken away, but not freed yet
#define PAGE_NO_RUN (1ull << 63)
#define ADDRESS_MASK 0x000FFFFFFFFFF000ull

#define TABLE_SIZE 512
#define TABLE_PAGES (512ull * PAGE_SIZE) // what one table of pages covers
#define USER_SLOT (USER_START >> 39) // each place in the top table is 512 GB
#define EFER 0xC0000080
#define EFER_NO_RUN (1 << 11)

static bool has_no_run = false;

// Make the CPU forget pages it remembered.
static void forget_pages() {
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

void user_memory_changed() {
    uint64_t memory = user_memory_current() & ADDRESS_MASK;
    uint32_t others = 0;

    forget_pages();
    for (int i = 0; i < processors_count(); i++) {
        if (i != processors_current() && memory != 0 && (processors_page_table_of(i)[USER_SLOT] & ADDRESS_MASK) == memory) {
            others |= 1u << i;
        }
    }
    if (others != 0) {
        processors_forget_pages(others);
    }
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
    forget_pages();
    if (entry & PAGE_PRESENT) {
        free_table(entry, 3);
    }
}

// Copy a table and everything in it. Returns 0 if there isn't enough memory.
static uint64_t copy_table(uint64_t entry, int level) {
    const uint64_t* from = (const uint64_t*) (entry & ADDRESS_MASK);
    uint64_t* to = pages_available() > PROGRAM_KEEP_FREE_PAGES && !tasks_current()->is_stop_wanted ? pages_alloc(1) : NULL;

    if (to == NULL) {
        return 0;
    }
    uint64_t result = (uint64_t) to | (entry & ~ADDRESS_MASK);
    if (level == 0) {
        memcpy(to, from, PAGE_SIZE);
        return result;
    }

    memset(to, 0, PAGE_SIZE);
    for (int i = 0; i < TABLE_SIZE; i++) {
        if (from[i] & PAGE_PRESENT) {
            to[i] = copy_table(from[i], level - 1);
            if (to[i] == 0) {
                free_table(result, level);
                return 0;
            }
        } else {
            to[i] = from[i]; // a place that is kept free
        }
    }
    if (level == 1) {
        tasks_yield(); // 2 MB at a time
    }
    return result;
}

uint64_t user_memory_copy() {
    uint64_t entry = processors_page_table()[USER_SLOT];

    return entry & PAGE_PRESENT ? copy_table(entry, 3) : 0;
}

static uint64_t count_pages(uint64_t entry, int level) {
    const uint64_t* table = (const uint64_t*) (entry & ADDRESS_MASK);
    uint64_t count = 0;

    for (int i = 0; i < TABLE_SIZE; i++) {
        if (table[i] & PAGE_PRESENT) {
            count += level == 1 ? 1 : count_pages(table[i], level - 1);
        }
    }
    return count;
}

uint64_t user_memory_count(uint64_t memory) {
    return memory & PAGE_PRESENT ? count_pages(memory, 3) : 0;
}

uint64_t user_memory_of_processor(int number) {
    return processors_page_table_of(number)[USER_SLOT];
}

uint64_t user_memory_switch(uint64_t memory) {
    uint64_t old = processors_page_table()[USER_SLOT];

    if (memory != old) {
        processors_page_table()[USER_SLOT] = memory;
        forget_pages();
    }

    return old;
}

uint64_t user_memory_current() {
    return processors_page_table()[USER_SLOT];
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

bool user_memory_set_page(uint64_t address, bool can_read, bool can_write, bool can_run) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL) {
        return false;
    }

    bool is_usable = can_read || can_write || can_run;
    if (!(*entry & PAGE_PRESENT)) {
        if (!is_usable) {
            *entry = PAGE_KEPT_FREE;
            return true;
        }
        if (user_memory_add_page(address, false, false) == NULL) {
            return false;
        }
    }

    // a page that the program can't use keeps what is in it
    *entry &= ADDRESS_MASK;
    *entry |= PAGE_PRESENT | (is_usable ? PAGE_USER : 0) | (can_write ? PAGE_WRITABLE : 0);
    *entry |= has_no_run && !can_run ? PAGE_NO_RUN : 0;
    return true;
}

bool user_memory_is_taken(uint64_t address) {
    uint64_t* entry = is_user_address(address) ? find_page(address, false) : NULL;

    return entry != NULL && *entry != 0;
}

uint64_t user_memory_find_free(uint64_t start, uint64_t end, uint64_t size) {
    uint64_t found = start;

    for (uint64_t address = start; address < end && address - found < size;) {
        uint64_t* entry = find_page(address, false);

        if (entry == NULL) {
            address = (address / TABLE_PAGES + 1) * TABLE_PAGES;
            continue;
        }
        address += PAGE_SIZE;
        if (*entry != 0) {
            found = address;
        }
    }

    return found < end && size <= end - found ? found : 0;
}

// Take pages away, or free those that were taken away. True if there were any.
static bool remove_pages(uint64_t start, uint64_t end, bool is_freeing) {
    bool is_any = false;

    for (uint64_t address = start; address < end;) {
        uint64_t* entry = find_page(address, false);

        if (entry == NULL) {
            address = (address / TABLE_PAGES + 1) * TABLE_PAGES;
            continue;
        }
        if (is_freeing && (*entry & PAGE_LEAVING)) {
            pages_free((void*) (*entry & ADDRESS_MASK), 1);
            *entry = 0;
        } else if (!is_freeing) {
            is_any |= *entry & PAGE_PRESENT;
            *entry = *entry & PAGE_PRESENT ? (*entry & ADDRESS_MASK) | PAGE_LEAVING : 0;
        }
        address += PAGE_SIZE;
    }

    return is_any;
}

void user_memory_remove(uint64_t start, uint64_t end) {
    // another processor may still use the pages until it has forgotten them
    if (remove_pages(start, end, false)) {
        user_memory_changed();
        remove_pages(start, end, true);
    }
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

        if (entry == NULL || !(*entry & PAGE_PRESENT) || !(*entry & PAGE_USER) || (can_write && !(*entry & PAGE_WRITABLE))) {
            return false;
        }
    }

    return true;
}

bool user_memory_is_fine(uint64_t address, uint64_t error_code) {
    uint64_t* entry = is_user_address(address) ? find_page(address, false) : NULL;
    bool is_writing = error_code & 2;
    bool is_running = error_code & 16;

    return entry != NULL && (*entry & PAGE_PRESENT) && (*entry & PAGE_USER) && !(error_code & 8)
        && (!is_writing || (*entry & PAGE_WRITABLE)) && (!is_running || !(*entry & PAGE_NO_RUN));
}

bool user_memory_replace_lost(uint64_t address) {
    struct Task* task = tasks_current();

    if (task == NULL || !tasks_program(task)->had_threads || !is_user_address(address)
        || user_memory_add_page(address / PAGE_SIZE * PAGE_SIZE, true, false) == NULL) {
        return false;
    }
    forget_pages();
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
