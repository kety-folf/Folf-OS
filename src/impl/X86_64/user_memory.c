#include "user_memory.h"
#include "layout.h"
#include "pages.h"
#include "processors.h"
#include "shared_memory.h"
#include "program.h"
#include "string.h"
#include "tasks.h"

#define PAGE_PRESENT (1ull << 0)
#define PAGE_WRITABLE (1ull << 1)
#define PAGE_USER (1ull << 2)
#define PAGE_KEPT_FREE (1ull << 9) // the CPU ignores this; there is no page
#define PAGE_LEAVING (1ull << 10) // ignored too: taken away, but not freed yet
#define PAGE_SHARED (1ull << 11) // ignored: other programs may have it too
#define PAGE_PROTECTED (1ull << 52) // ignored: shared, and must never become writable
#define PAGE_NO_RUN (1ull << 63)
#define ADDRESS_MASK 0x000FFFFFFFFFF000ull

#define TABLE_SIZE 512
#define TABLE_PAGES (512ull * PAGE_SIZE) // what one table of pages covers
#define USER_SLOT (USER_START >> 39) // each place in the top table is 512 GB

// All real memory once more, only for the kernel. The pages of programs are used there,
// because the normal address could be covered by a low part.
#define REAL_SLOT 2
#define REAL_MEMORY ((uint64_t) REAL_SLOT << 39)

// The pages of a low part are in the same tables as all others of the program, in a place
// that is never used otherwise. So they are copied, counted and freed with them. The CPU
// finds them in two more tables, which are copies of the kernel's except for this part.
#define LOW_PLACE (USER_START + 0x4000000000)
#define LOW_TABLE 511 // where the address of the first one is, in the program's top table
#define LARGE_PAGE 0x200000ull // what an entry of the second one covers
#define MAX_LOW 128
#define SMALL_MEMORY 0x3800000ull // 56 MB: what is left of 64 MB, as some isn't usable

#define EFER 0xC0000080
#define EFER_NO_RUN (1 << 11)

static bool has_no_run = false;
static uint64_t low_end = USER_LOW_START;
static uint64_t* low_tables[MAX_LOW]; // the first ones, or NULL

static void* reach(uint64_t entry) {
    return (void*) (REAL_MEMORY + (entry & ADDRESS_MASK));
}

uint8_t* user_memory_reach(uint64_t page) {
    return reach(page);
}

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

// ---- The low part ----

void user_memory_keep_low() {
    uint64_t memory = pages_total() * PAGE_SIZE;
    uint64_t size = memory / 4 < USER_LOW_SIZE ? memory / 4 : USER_LOW_SIZE;

    if (memory < SMALL_MEMORY) {
        size = 0; // everything else needs it more
    }
    low_end = USER_LOW_START + size / LARGE_PAGE * LARGE_PAGE;
    pages_keep_for_programs(USER_LOW_START, low_end);
    page_table_l4[REAL_SLOT] = (uint64_t) page_table_l3 | PAGE_PRESENT | PAGE_WRITABLE;
}

uint64_t user_memory_low_end() {
    return low_end;
}

static uint64_t* get_low_table(uint64_t memory) {
    return memory & PAGE_PRESENT ? (uint64_t*) ((uint64_t*) (memory & ADDRESS_MASK))[LOW_TABLE] : NULL;
}

// What the CPU has to use for the first 512 GB
static uint64_t get_first_entry(uint64_t memory) {
    uint64_t* table = get_low_table(memory);

    return table != NULL ? (uint64_t) table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER
        : (uint64_t) page_table_l3 | PAGE_PRESENT | PAGE_WRITABLE;
}

static void use_memory(uint64_t memory) {
    processors_page_table()[USER_SLOT] = memory;
    processors_page_table()[0] = get_first_entry(memory);
    forget_pages();
}

static bool make_low_tables(uint64_t memory) {
    uint64_t* top = (uint64_t*) (memory & ADDRESS_MASK);
    uint64_t* first = pages_alloc(1);
    uint64_t* second = pages_alloc(1);
    int number = 0;

    while (number < MAX_LOW && low_tables[number] != NULL) {
        number++;
    }
    if (first == NULL || second == NULL || number == MAX_LOW) {
        if (first != NULL) {
            pages_free(first, 1);
        }
        if (second != NULL) {
            pages_free(second, 1);
        }
        return false;
    }

    memcpy(first, page_table_l3, PAGE_SIZE);
    first[0] = (uint64_t) second | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
    memcpy(second, page_table_l2, PAGE_SIZE);

    uint64_t place = top[LOW_PLACE >> 30 & (TABLE_SIZE - 1)];
    for (uint64_t i = USER_LOW_START / LARGE_PAGE; i < low_end / LARGE_PAGE; i++) {
        second[i] = place & PAGE_PRESENT ? ((const uint64_t*) (place & ADDRESS_MASK))[i] : 0;
    }
    low_tables[number] = first;
    top[LOW_TABLE] = (uint64_t) first;
    return true;
}

static void free_low_tables(uint64_t memory) {
    uint64_t* first = get_low_table(memory);

    for (int i = 0; first != NULL && i < MAX_LOW; i++) {
        if (low_tables[i] == first) {
            low_tables[i] = NULL;
        }
    }
    if (first != NULL) {
        ((uint64_t*) (memory & ADDRESS_MASK))[LOW_TABLE] = 0;
        pages_free((void*) (first[0] & ADDRESS_MASK), 1);
        pages_free(first, 1);
    }
}

void user_memory_kernel_changed() {
    for (int i = 0; i < MAX_LOW; i++) {
        if (low_tables[i] != NULL) {
            memcpy(low_tables[i] + 1, page_table_l3 + 1, PAGE_SIZE - sizeof(uint64_t));
        }
    }
}

// ---- All of it ----

void user_memory_create() {
    use_memory(0);
}

// Free a table and everything in it. Level 0 is a page of the program itself.
static void free_table(uint64_t entry, int level) {
    uint64_t* table = (uint64_t*) (entry & ADDRESS_MASK);

    if (level == 0 && (entry & PAGE_SHARED)) {
        shared_memory_remove_user((uint64_t) table);
        return;
    }
    for (int i = 0; level > 0 && i < TABLE_SIZE; i++) {
        if (table[i] & PAGE_PRESENT) {
            free_table(table[i], level - 1);
        }
    }

    pages_free(table, 1);
}

void user_memory_destroy() {
    uint64_t entry = processors_page_table()[USER_SLOT];

    use_memory(0);
    free_low_tables(entry);
    if (entry & PAGE_PRESENT) {
        free_table(entry, 3);
    }
    shared_memory_clean();
}

// Copy a table and everything in it. Returns 0 if there isn't enough memory.
static uint64_t copy_table(uint64_t entry, int level) {
    if (level == 0 && (entry & PAGE_SHARED)) {
        shared_memory_add_user(entry & ADDRESS_MASK);
        return entry;
    }

    const uint64_t* from = (const uint64_t*) (entry & ADDRESS_MASK);
    uint64_t* to = tasks_current()->is_stop_wanted ? NULL : level == 0 ? pages_alloc_for_program(PROGRAM_KEEP_FREE_PAGES)
        : pages_available_for_kernel() > PROGRAM_KEEP_FREE_PAGES ? pages_alloc(1) : NULL;

    if (to == NULL) {
        return 0;
    }
    uint64_t result = (uint64_t) to | (entry & ~ADDRESS_MASK);
    if (level == 0) {
        memcpy(reach((uint64_t) to), reach((uint64_t) from), PAGE_SIZE);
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

    uint64_t copy = entry & PAGE_PRESENT ? copy_table(entry, 3) : 0;

    if (copy != 0 && get_low_table(copy) != NULL) {
        ((uint64_t*) (copy & ADDRESS_MASK))[LOW_TABLE] = 0; // that is the one of the original
        if (!make_low_tables(copy)) {
            free_table(copy, 3);
            return 0;
        }
    }
    return copy;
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

// The entry of a page in any memory. If there is none, next is where to go on.
static uint64_t look_at(uint64_t memory, uint64_t address, uint64_t* next) {
    uint64_t place = address < USER_START ? address + LOW_PLACE : address;

    for (int shift = 30; shift >= 12; shift -= 9) {
        uint64_t size = 1ull << (shift + 9);

        if (!(memory & PAGE_PRESENT)) {
            *next = (address / size + 1) * size;
            return 0;
        }
        memory = ((const uint64_t*) (memory & ADDRESS_MASK))[place >> shift & (TABLE_SIZE - 1)];
    }
    *next = address + PAGE_SIZE;
    return memory & (PAGE_PRESENT | PAGE_KEPT_FREE) ? memory : 0;
}

bool user_memory_next_part(uint64_t memory, struct MemoryPart* part) {
    const uint64_t rights = PAGE_PRESENT | PAGE_USER | PAGE_WRITABLE | PAGE_NO_RUN;
    uint64_t address = part->end != 0 ? part->end : USER_LOW_START;
    uint64_t entry = 0;
    uint64_t next;

    for (; entry == 0; address = entry == 0 ? next : address) {
        if (address >= low_end && address < USER_START) {
            address = USER_START;
        }
        if (address >= USER_STACK_END) {
            return false;
        }
        entry = look_at(memory, address, &next);
    }

    uint64_t last = address < USER_START ? low_end : USER_STACK_END;
    bool is_usable = (entry & PAGE_PRESENT) && (entry & PAGE_USER);
    *part = (struct MemoryPart) { address, next, is_usable, is_usable && (entry & PAGE_WRITABLE), is_usable && !(entry & PAGE_NO_RUN) };
    while (part->end < last) {
        uint64_t other = look_at(memory, part->end, &next);

        if (other == 0 || ((other ^ entry) & rights) != 0) {
            break;
        }
        part->end = next;
    }
    return true;
}

uint64_t user_memory_of_processor(int number) {
    return processors_page_table_of(number)[USER_SLOT];
}

uint64_t user_memory_switch(uint64_t memory) {
    uint64_t old = processors_page_table()[USER_SLOT];

    if (memory != old) {
        use_memory(memory);
    }

    return old;
}

uint64_t user_memory_current() {
    return processors_page_table()[USER_SLOT];
}

// Find the entry for a page. Missing tables are made if asked, otherwise the
// result is NULL.
static uint64_t* find_page(uint64_t address, bool make_tables) {
    uint64_t low_address = address < USER_START ? address : 0;

    address += low_address != 0 ? LOW_PLACE : 0;
    uint64_t* entry = &processors_page_table()[address >> 39 & (TABLE_SIZE - 1)];

    for (int shift = 30; shift >= 12; shift -= 9) {
        if (!(*entry & PAGE_PRESENT)) {
            uint64_t* table = make_tables ? pages_alloc(1) : NULL;

            if (table == NULL) {
                return NULL;
            }
            memset(table, 0, PAGE_SIZE);
            *entry = (uint64_t) table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
            if (low_address != 0 && shift == 12) {
                const uint64_t* first = get_low_table(user_memory_current());
                ((uint64_t*) (first[0] & ADDRESS_MASK))[low_address / LARGE_PAGE] = *entry;
            }
        }
        entry = (uint64_t*) (*entry & ADDRESS_MASK) + (address >> shift & (TABLE_SIZE - 1));
    }

    return entry;
}

// Where the part of memory with this address ends, or 0 if programs can't have it
static uint64_t find_end(uint64_t address) {
    if (address >= USER_START) {
        return address < USER_STACK_END ? USER_STACK_END : 0;
    }
    return address >= USER_LOW_START && address < low_end && get_low_table(user_memory_current()) != NULL ? low_end : 0;
}

static bool is_user_address(uint64_t address) {
    return find_end(address) != 0;
}

bool user_memory_is_place(uint64_t address, uint64_t size) {
    return is_user_address(address) && size <= find_end(address) - address;
}

bool user_memory_add_low() {
    // this makes the top table, if there isn't one yet
    return find_page(USER_START, true) != NULL && make_low_tables(user_memory_current()) && (use_memory(user_memory_current()), true);
}

uint8_t* user_memory_add_page(uint64_t address, bool can_write, bool can_run) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL) {
        return NULL;
    }

    if (!(*entry & PAGE_PRESENT)) {
        void* page = pages_alloc_for_program(PROGRAM_KEEP_FREE_PAGES);

        if (page == NULL) {
            return NULL;
        }
        memset(reach((uint64_t) page), 0, PAGE_SIZE);
        *entry = (uint64_t) page | PAGE_PRESENT | PAGE_USER | (has_no_run ? PAGE_NO_RUN : 0);
    }

    if (can_write) {
        *entry |= PAGE_WRITABLE;
    }
    if (can_run) {
        *entry &= ~PAGE_NO_RUN;
    }

    return reach(*entry);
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

    if (can_write && (*entry & PAGE_SHARED)) {
        if (*entry & PAGE_PROTECTED) {
            return false;
        }
        shared_memory_will_change(*entry & ADDRESS_MASK);
    }

    // a page that the program can't use keeps what is in it
    *entry &= ADDRESS_MASK | PAGE_SHARED | PAGE_PROTECTED;
    *entry |= PAGE_PRESENT | (is_usable ? PAGE_USER : 0) | (can_write ? PAGE_WRITABLE : 0);
    *entry |= has_no_run && !can_run ? PAGE_NO_RUN : 0;
    return true;
}

bool user_memory_set_shared(uint64_t address, uint64_t page, bool can_read, bool can_write, bool can_run, bool is_protected) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL || *entry != 0) {
        return false;
    }
    *entry = page | PAGE_PRESENT | PAGE_SHARED | (is_protected ? PAGE_PROTECTED : 0);
    shared_memory_add_user(page);
    return user_memory_set_page(address, can_read, can_write, can_run);
}

static uint64_t find_shared_entry(uint64_t address) {
    uint64_t* entry = is_user_address(address) ? find_page(address, false) : NULL;

    return entry != NULL && (*entry & PAGE_PRESENT) && (*entry & PAGE_SHARED) ? *entry : 0;
}

uint64_t user_memory_find_shared(uint64_t address) {
    uint64_t entry = find_shared_entry(address);

    return entry != 0 ? (entry & ADDRESS_MASK) + address % PAGE_SIZE : 0;
}

bool user_memory_is_protected(uint64_t address) {
    return find_shared_entry(address) & PAGE_PROTECTED;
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
            if (*entry & PAGE_SHARED) {
                shared_memory_remove_user(*entry & ADDRESS_MASK);
            } else {
                pages_free((void*) (*entry & ADDRESS_MASK), 1);
            }
            *entry = 0;
        } else if (!is_freeing) {
            is_any |= *entry & PAGE_PRESENT;
            *entry = *entry & PAGE_PRESENT ? (*entry & (ADDRESS_MASK | PAGE_SHARED)) | PAGE_LEAVING : 0;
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
        shared_memory_clean();
    }
}

bool user_memory_check(uint64_t address, uint64_t size, bool can_write) {
    if (size == 0) {
        return true;
    }
    if (!user_memory_is_place(address, size)) {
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
