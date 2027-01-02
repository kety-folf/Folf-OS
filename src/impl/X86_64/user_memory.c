#include "user_memory.h"
#include "layout.h"
#include "pages.h"
#include "processors.h"
#include "shared_memory.h"
#include "program.h"
#include "string.h"
#include "swap.h"
#include "tasks.h"

#define PAGE_PRESENT (1ull << 0)
#define PAGE_WRITABLE (1ull << 1)
#define PAGE_USER (1ull << 2)
#define PAGE_USED (1ull << 5) // the CPU sets this when a program uses it
#define PAGE_WRITTEN (1ull << 6) // and this when it writes there
#define PAGE_KEPT_FREE (1ull << 9) // the CPU ignores this; there is no page. With PAGE_USER, it comes later.
#define PAGE_LEAVING (1ull << 10) // ignored too: taken away, but not freed yet
#define PAGE_SHARED (1ull << 11) // ignored: other programs may have it too
#define PAGE_PROTECTED (1ull << 52) // ignored: shared, and must never become writable
#define PAGE_COPY (1ull << 53) // ignored: the program can write to it, but must get its own page first
#define PAGE_LOADED (1ull << 54) // ignored: shared, but changes are only for this program
#define PAGE_SWAPPED (1ull << 55) // it is in the swap file, and the address is its place there
#define PAGE_FAR (1ull << 56) // shared and loaded, but not in this table: a SharedPage knows where it is
#define PAGE_AWAY (PAGE_SWAPPED | PAGE_FAR)
#define PAGE_NO_RUN (1ull << 63)
#define ADDRESS_MASK 0x000FFFFFFFFFF000ull
#define FAR_SHIFT 8 // the address of a SharedPage is a multiple of 16, and has to fit in there

#define PROMISED (PAGE_KEPT_FREE | PAGE_USER)
#define PAGES_AT_ONCE 16 // that are added for a promise
#define KEPT_PLACES 32 // in the swap file, so that what is there can always change places with others
#define KEEP_WITH_SWAP 1024 // 4 MB that programs leave free, as long as there is a swap file
_Static_assert(PAGES_AT_ONCE == SWAP_MOST_AT_ONCE, "The swap file works with as many");

#define TABLE_SIZE 512
#define NUM_PLACES ((uint64_t) TABLE_SIZE * TABLE_SIZE * TABLE_SIZE)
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

static uint64_t find_end(uint64_t address);

static void* reach(uint64_t entry) {
    return (void*) (REAL_MEMORY + (entry & ADDRESS_MASK));
}

// In the swap file
static uint32_t place_of(uint64_t entry) {
    return (entry & ADDRESS_MASK) / PAGE_SIZE;
}

static uint64_t to_far(uint64_t entry, const struct SharedPage* page) {
    return (entry & ~(ADDRESS_MASK | PAGE_PRESENT | PAGE_USED | PAGE_WRITTEN)) | PAGE_FAR | (uint64_t) page << FAR_SHIFT;
}

static struct SharedPage* page_of(uint64_t entry) {
    return (struct SharedPage*) ((entry & ADDRESS_MASK) >> FAR_SHIFT);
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

// The same on other processors that use this memory now.
static void forget_on_others(uint64_t memory) {
    uint32_t others = 0;

    memory &= ADDRESS_MASK;
    for (int i = 0; i < processors_count(); i++) {
        if (i != processors_current() && memory != 0 && (processors_page_table_of(i)[USER_SLOT] & ADDRESS_MASK) == memory) {
            others |= 1u << i;
        }
    }
    if (others != 0) {
        processors_forget_pages(others);
    }
}

void user_memory_changed() {
    forget_pages();
    forget_on_others(user_memory_current());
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

// ---- The swap file ----

// What a disk is using. Each task can have one.
static struct {
    uint64_t start;
    uint64_t end;
} held[MAX_TASKS];

static uint64_t originals[MAX_TASKS]; // of each task that is making other memory, as in the top table
static uint64_t copies[MAX_TASKS]; // what it is making with fork
static int hand_task = 0; // where to look next for pages that can go
static uint64_t hand_place = 0;
static const uint64_t* kept_entry = NULL; // this one is being copied

// Find the next page with one of these bits in any memory, at this place or after it. Places are
// counted in pages from USER_START. NULL at the end.
static uint64_t* next_entry(uint64_t memory, uint64_t* place, uint64_t bits, uint64_t end) {
    const uint64_t* top = (const uint64_t*) (memory & ADDRESS_MASK);

    while ((memory & PAGE_PRESENT) && *place < end) {
        uint64_t second = top[*place >> 18];
        uint64_t third = second & PAGE_PRESENT ? ((const uint64_t*) (second & ADDRESS_MASK))[*place >> 9 & (TABLE_SIZE - 1)] : 0;

        if (!(second & PAGE_PRESENT)) {
            *place = ((*place >> 18) + 1) << 18;
            continue;
        }
        if (!(third & PAGE_PRESENT)) {
            *place = ((*place >> 9) + 1) << 9;
            continue;
        }
        uint64_t* table = (uint64_t*) (third & ADDRESS_MASK);
        do {
            uint64_t* entry = &table[*place % TABLE_SIZE];

            if (*entry & bits) {
                return entry;
            }
        } while (++*place % TABLE_SIZE != 0 && *place < end);
    }
    return NULL;
}

static uint64_t memory_of_task(int number) {
    const struct Task* task = tasks_get(number);

    return task->state == TASK_FREE || task->program != NULL ? 0 : tasks_memory(task);
}

static bool is_held(uint64_t memory, uint64_t place) {
    uint64_t address = USER_START + place * PAGE_SIZE;

    address -= address >= LOW_PLACE && address < LOW_PLACE + low_end ? LOW_PLACE : 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (held[i].end > address && held[i].start < address + PAGE_SIZE
            && (tasks_memory(tasks_get(i)) & ADDRESS_MASK) == (memory & ADDRESS_MASK)) {
            return true;
        }
    }
    return false;
}

static uint64_t get_place(uint64_t address) {
    return (address < USER_START ? address + LOW_PLACE - USER_START : address - USER_START) / PAGE_SIZE;
}

// While a task makes other memory, it may have only one of the two, or a copy isn't complete yet.
// So there are three times as many numbers as tasks, and some memories have two.
static uint64_t memory_of_sharer(int number) {
    int task = number % MAX_TASKS;

    return number < MAX_TASKS ? memory_of_task(task) : number < 2 * MAX_TASKS ? copies[task] : originals[task];
}

// After fork, others can have the same page, and always at the same address. Find the next one
// that has the same as entry there, either in memory or in the swap file. NULL if there are no more.
static uint64_t* next_sharer(uint64_t memory, uint64_t place, uint64_t entry, int* number, uint64_t* other_memory) {
    const uint64_t same = ADDRESS_MASK | PAGE_PRESENT | PAGE_SWAPPED;

    for (; *number < 3 * MAX_TASKS; (*number)++) {
        uint64_t at = place;

        *other_memory = memory_of_sharer(*number);
        if ((*other_memory & ADDRESS_MASK) == (memory & ADDRESS_MASK)) {
            continue;
        }
        uint64_t* other = next_entry(*other_memory, &at, PAGE_PRESENT | PAGE_SWAPPED, place + 1);
        if (other != NULL && ((*other ^ entry) & same) == 0) {
            (*number)++;
            return other;
        }
    }
    return NULL;
}

static bool is_used(uint64_t memory, uint64_t place, uint64_t* entry) {
    bool was_used = *entry & PAGE_USED;
    uint64_t other_memory;
    uint64_t* other;
    int number = 0;

    *entry &= ~PAGE_USED;
    while (pages_is_shared((const void*) (*entry & ADDRESS_MASK)) && (other = next_sharer(memory, place, *entry, &number, &other_memory)) != NULL) {
        was_used |= *other & PAGE_USED;
        *other &= ~PAGE_USED;
    }
    return was_used;
}

// Find some pages that weren't used since the last time.
static int find_unused(uint64_t memory, uint64_t** entries, uint64_t* places) {
    uint64_t* entry;
    int count = 0;

    while (count < PAGES_AT_ONCE && (entry = next_entry(memory, &hand_place, PAGE_PRESENT, NUM_PLACES)) != NULL) {
        bool can_leave = !(*entry & PAGE_SHARED) || (*entry & PAGE_LOADED);
        if (can_leave && entry != kept_entry && !is_held(memory, hand_place) && !is_used(memory, hand_place, entry)) {
            entries[count] = entry;
            places[count++] = hand_place;
        }
        hand_place++;
    }
    return count;
}

static uint64_t to_swapped(uint64_t entry, uint32_t place) {
    return (entry & ~(ADDRESS_MASK | PAGE_PRESENT | PAGE_USED | PAGE_WRITTEN)) | PAGE_SWAPPED | (uint64_t) place * PAGE_SIZE;
}

static uint64_t from_swapped(uint64_t entry, uint64_t page) {
    return (entry & ~(ADDRESS_MASK | PAGE_SWAPPED)) | page | PAGE_PRESENT;
}

// This page has what is in the swap file now, so use it for everyone who had that.
static void come_back(uint64_t memory, uint64_t* entry, uint64_t place, uint64_t page) {
    uint64_t old = *entry;
    uint64_t other_memory;
    uint64_t* other;
    int number = 0;

    *entry = from_swapped(old, page);
    while (swap_is_shared(place_of(old)) && (other = next_sharer(memory, place, old, &number, &other_memory)) != NULL) {
        if (!pages_share((void*) page)) {
            break;
        }
        // now they have to copy it before they change it
        *other = from_swapped(*other, page);
        *other = *other & PAGE_WRITABLE ? (*other & ~PAGE_WRITABLE) | PAGE_COPY : *other;
        *entry = *entry & PAGE_WRITABLE ? (*entry & ~PAGE_WRITABLE) | PAGE_COPY : *entry;
        swap_give_back(place_of(old));
    }
    swap_give_back(place_of(old));
}

// Some of these pages leave. What nobody wants any more isn't in any table.
struct Leaving {
    uint64_t page;
    uint64_t* entry; // of the one that had it, or NULL
    uint64_t place;
    struct SharedPage* shared; // or NULL
};

// Write pages to the swap file, next to each other. False if the disk can't.
static bool write_away(uint64_t memory, const struct Leaving* leaving, uint32_t first, int count) {
    for (int i = 0; i < count; i++) {
        memcpy(swap_buffer() + i * PAGE_SIZE, reach(leaving[i].page), PAGE_SIZE);
    }
    bool is_written = count == 0 || swap_write(first, count);
    for (int i = 0; i < count; i++) {
        if (leaving[i].shared != NULL && is_written) {
            shared_memory_left(leaving[i].shared, first + i);
        } else if (leaving[i].shared != NULL) {
            swap_give_back(first + i); // it is still in memory
        } else if (is_written) {
            pages_release((void*) leaving[i].page);
        } else {
            come_back(memory, leaving[i].entry, leaving[i].place, leaving[i].page);
        }
    }
    return is_written;
}

// Take pages away from the program, and others that have them too. Returns how many.
static int send_away(uint64_t memory, uint64_t** entries, const uint64_t* places, int count) {
    struct Leaving leaving[PAGES_AT_ONCE];
    uint64_t other_memory;
    uint64_t* other;
    uint32_t first;
    int num_leaving = 0;

    count = swap_take(count, &first);
    for (int i = 0; i < count; i++) {
        uint64_t old = *entries[i];
        uint64_t page = old & ADDRESS_MASK;
        uint32_t place = first + num_leaving;
        struct SharedPage* shared = NULL;
        int number = 0;

        if (old & PAGE_SHARED) {
            shared = shared_memory_let_go(page);
            *entries[i] = to_far(old, shared);
            if (!shared_memory_is_loose(shared)) {
                continue; // others still use it
            }
        } else {
            while (pages_is_shared((const void*) page) && (other = next_sharer(memory, places[i], old, &number, &other_memory)) != NULL) {
                if (other != kept_entry && !is_held(other_memory, places[i]) && swap_share(place)) {
                    *other = to_swapped(*other, place);
                    forget_on_others(other_memory);
                    pages_release((void*) page);
                }
            }
            *entries[i] = to_swapped(old, place);
        }
        leaving[num_leaving++] = (struct Leaving) { page, entries[i], places[i], shared };
    }
    for (int i = num_leaving; i < count; i++) {
        swap_give_back(first + i);
    }
    if (count == 0) {
        return 0;
    }
    // nobody can change them from here on
    forget_pages();
    forget_on_others(memory);
    return write_away(memory, leaving, first, num_leaving) ? count : 0;
}

// Pages that were loaded, but that nobody has in its tables
static int send_loose() {
    struct SharedPage* pages[PAGES_AT_ONCE];
    struct Leaving leaving[PAGES_AT_ONCE];
    uint32_t first;
    int count = shared_memory_find_loose(pages, PAGES_AT_ONCE);

    count = count > 0 ? swap_take(count, &first) : 0;
    for (int i = 0; i < count; i++) {
        leaving[i] = (struct Leaving) { .page = shared_memory_address(pages[i]), .shared = pages[i] };
    }
    return count > 0 && write_away(0, leaving, first, count) ? count : 0;
}

// Look at each program in turn, like the hand of a clock. Returns how many pages left.
static int make_room() {
    uint64_t* entries[PAGES_AT_ONCE];
    uint64_t places[PAGES_AT_ONCE];

    // once to see which pages are used, and once more to take them
    for (int ends = 0; ends <= 2 * MAX_TASKS && swap_available() > 0;) {
        uint64_t memory = memory_of_task(hand_task);
        int count = find_unused(memory, entries, places);

        if (count > 0) {
            return send_away(memory, entries, places, count);
        }
        hand_task = (hand_task + 1) % MAX_TASKS;
        hand_place = 0;
        ends++;
    }
    return swap_available() > 0 ? send_loose() : 0;
}

static void* take_page_and_keep(uint64_t keep_free, uint64_t keep_places) {
    while (swap_available() > keep_places) {
        void* page = pages_alloc_for_program(KEEP_WITH_SWAP);

        if (page != NULL) {
            return page;
        }
        if (make_room() == 0) {
            break;
        }
    }
    return pages_alloc_for_program(keep_free);
}

void* user_memory_take_page() {
    return take_page_and_keep(PROGRAM_KEEP_FREE_PAGES, KEPT_PLACES);
}

void* user_memory_take_page_back() {
    return take_page_and_keep(PROGRAM_KEEP_FREE_PAGES, 0);
}

bool user_memory_has_room_back() {
    return pages_available_for_kernel() > KEEP_WITH_SWAP;
}

uint64_t user_memory_room() {
    uint64_t places = swap_available();

    return pages_available() + (places > KEPT_PLACES ? places - KEPT_PLACES : 0);
}

// Tables aren't pages of a program, but big programs need many of them.
static void* take_table() {
    while (swap_available() > 0 && pages_available_for_kernel() <= PROGRAM_KEEP_FREE_PAGES && make_room() > 0) {
    }
    return pages_alloc_single();
}

static void make_near(uint64_t* entry) {
    *entry = (*entry & ~(ADDRESS_MASK | PAGE_FAR)) | shared_memory_use_again(page_of(*entry)) | PAGE_PRESENT;
}

// The same for what was loaded. The ones after it are probably next, if they are in memory too.
static bool bring_near(uint64_t* entry, uint64_t place) {
    struct SharedPage* pages[PAGES_AT_ONCE];
    int most = PAGES_AT_ONCE - place % PAGES_AT_ONCE;
    int count = 0;

    while (count < most && (entry[count] & PAGE_FAR)) {
        pages[count] = page_of(entry[count]);
        count++;
    }
    if (!shared_memory_get_back(pages, count)) {
        return false;
    }
    for (int i = 0; i < count; i++) {
        if (shared_memory_address(pages[i]) != 0) {
            make_near(&entry[i]);
        }
    }
    *entry |= PAGE_USED;
    return true;
}

// Get a page back, and those after it that left together with it. False if there is no memory
// left, or if the disk can't read it.
static bool bring_in(uint64_t memory, uint64_t* entry, uint64_t place, uint64_t keep_free) {
    void* pages[PAGES_AT_ONCE];
    uint32_t first = place_of(*entry);
    int start = place % PAGES_AT_ONCE;
    int count = 1;

    if (*entry & PAGE_FAR) {
        return bring_near(entry, place);
    }
    pages[0] = take_page_and_keep(keep_free, 0);
    if (pages[0] == NULL) {
        return false;
    }
    while (start + count < PAGES_AT_ONCE && (entry[count] & PAGE_SWAPPED) && place_of(entry[count]) == first + count) {
        pages[count] = pages_alloc_for_program(KEEP_WITH_SWAP);
        if (pages[count] == NULL) {
            break;
        }
        count++;
    }
    bool is_read = swap_read(first, count);
    for (int i = 0; i < count; i++) {
        if (is_read) {
            memcpy(reach((uint64_t) pages[i]), swap_buffer() + i * PAGE_SIZE, PAGE_SIZE);
            come_back(memory, &entry[i], place + i, (uint64_t) pages[i]);
        } else {
            pages_free(pages[i], 1);
        }
    }
    *entry |= is_read ? PAGE_USED : 0;
    return is_read;
}

bool user_memory_bring_back() {
    // programs that are just starting another one are missed at first
    for (int round = 0; round < 100 && swap_used() > 0; round++) {
        for (int i = 0; i < MAX_TASKS; i++) {
            uint64_t place = 0;
            uint64_t* entry;

            while ((entry = next_entry(memory_of_task(i), &place, PAGE_SWAPPED, NUM_PLACES)) != NULL) {
                if (!user_memory_has_room_back() || tasks_is_interrupted() || !bring_in(memory_of_task(i), entry, place, KEEP_WITH_SWAP)) {
                    return false;
                }
                tasks_yield();
            }
        }
        bool is_fine = true;
        while (shared_memory_bring_back(&is_fine)) {
            if (!is_fine || tasks_is_interrupted()) {
                return false;
            }
            tasks_yield();
        }
        tasks_rest();
    }
    return swap_used() == 0;
}

// A processor with nothing to do has a task without a number.
static bool is_program_number(int number) {
    return number >= 0 && number < MAX_TASKS;
}

bool user_memory_hold(uint64_t address, uint64_t size, bool can_write) {
    struct Task* task = tasks_current();

    if (task == NULL || !is_program_number(tasks_number(task)) || size == 0 || find_end(address) == 0) {
        return true;
    }
    held[tasks_number(task)].start = address;
    held[tasks_number(task)].end = address + size;
    return user_memory_check(address, size, can_write);
}

void user_memory_let_go() {
    if (tasks_current() != NULL && is_program_number(tasks_number(tasks_current()))) {
        held[tasks_number(tasks_current())].end = 0;
    }
}

// ---- All of it ----

void user_memory_create() {
    use_memory(0);
}

// Free a table and everything in it. Level 0 is a page of the program itself.
static void free_table(uint64_t entry, int level) {
    uint64_t* table = (uint64_t*) (entry & ADDRESS_MASK);

    if (level == 0) {
        if (entry & PAGE_SHARED) {
            shared_memory_remove_user((uint64_t) table);
        } else {
            pages_release(table);
        }
        return;
    }
    for (int i = 0; i < TABLE_SIZE; i++) {
        if (table[i] & PAGE_PRESENT) {
            free_table(table[i], level - 1);
        } else if (table[i] & PAGE_SWAPPED) {
            swap_give_back(place_of(table[i]));
        } else if (table[i] & PAGE_FAR) {
            shared_memory_remove_far_user(page_of(table[i]));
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

// Let a copy of the program have this page too. Returns the entry for it, or 0 if there isn't
// enough memory.
static uint64_t copy_page(uint64_t* entry) {
    void* page = (void*) (*entry & ADDRESS_MASK);

    if (*entry & PAGE_SHARED) {
        shared_memory_add_user((uint64_t) page);
        return *entry;
    }
    if (pages_share(page)) {
        if (*entry & PAGE_WRITABLE) {
            *entry = (*entry & ~PAGE_WRITABLE) | PAGE_COPY;
        }
        return *entry;
    }

    void* new = pages_alloc_for_program(PROGRAM_KEEP_FREE_PAGES);
    if (new == NULL) {
        return 0;
    }
    memcpy(reach((uint64_t) new), reach((uint64_t) page), PAGE_SIZE);
    return (uint64_t) new | (*entry & ~ADDRESS_MASK);
}

// Copy a table and everything in it. The new one is in its place from the start, because pages can
// leave meanwhile, and then all that have them must be found. False if there isn't enough memory.
static bool copy_table(uint64_t entry, int level, uint64_t* place) {
    uint64_t* from = (uint64_t*) (entry & ADDRESS_MASK);
    uint64_t* to = !tasks_current()->is_stop_wanted && user_memory_room() > PROGRAM_KEEP_FREE_PAGES ? take_table() : NULL;

    if (to == NULL) {
        return false;
    }
    memset(to, 0, PAGE_SIZE);
    *place = (uint64_t) to | (entry & ~ADDRESS_MASK);
    for (int i = 0; i < TABLE_SIZE; i++) {
        // one place in the swap file can be for both
        if ((from[i] & PAGE_SWAPPED) && !swap_share(place_of(from[i]))) {
            return false;
        }
        if (!(from[i] & PAGE_PRESENT)) {
            to[i] = from[i]; // a place that is kept free
            if (from[i] & PAGE_FAR) {
                shared_memory_add_far_user(page_of(from[i]));
            }
        } else if (level > 1) {
            if (!copy_table(from[i], level - 1, &to[i])) {
                return false;
            }
        } else {
            to[i] = copy_page(&from[i]);
            if (to[i] == 0) {
                return false;
            }
        }
    }
    if (level == 1) {
        // 2 MB at a time. Other threads must know first that they can't write there any more.
        user_memory_changed();
        tasks_yield();
    }
    return true;
}

uint64_t user_memory_copy() {
    uint64_t entry = processors_page_table()[USER_SLOT];
    uint64_t* copy = &copies[tasks_number(tasks_current())];

    originals[tasks_number(tasks_current())] = entry;
    bool is_fine = (entry & PAGE_PRESENT) && copy_table(entry, 3, copy);
    user_memory_changed(); // also if it stopped halfway

    if (is_fine && get_low_table(*copy) != NULL) {
        ((uint64_t*) (*copy & ADDRESS_MASK))[LOW_TABLE] = 0; // that is the one of the original
        is_fine = make_low_tables(*copy);
    }
    uint64_t result = is_fine ? *copy : 0;
    if (!is_fine) {
        uint64_t rest = *copy;

        user_memory_copy_done();
        if (rest != 0) {
            free_table(rest, 3);
        }
    }
    return result;
}

void user_memory_copy_done() {
    copies[tasks_number(tasks_current())] = 0;
    user_memory_put_aside(0);
}

void user_memory_put_aside(uint64_t memory) {
    originals[tasks_number(tasks_current())] = memory;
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

static bool can_be_written(uint64_t entry) {
    return entry & (PAGE_WRITABLE | PAGE_COPY);
}

// The entry of a page in any memory. If there is none, next is where to go on.
static uint64_t look_at(uint64_t memory, uint64_t address, uint64_t* next) {
    uint64_t place = address < USER_START ? address + LOW_PLACE : address;

    for (int shift = 30; shift >= 12; shift -= 9) {
        uint64_t size = 1ull << (shift + 9);

        if (!(memory & PAGE_PRESENT)) {
            *next = (address / size + 1) * size;
            return shift == 12 ? memory : 0; // all pages of a missing table can be promised
        }
        memory = ((const uint64_t*) (memory & ADDRESS_MASK))[place >> shift & (TABLE_SIZE - 1)];
    }
    *next = address + PAGE_SIZE;
    return memory & (PAGE_PRESENT | PAGE_KEPT_FREE | PAGE_AWAY) ? memory : 0;
}

bool user_memory_next_part(uint64_t memory, struct MemoryPart* part) {
    const uint64_t rights = PAGE_USER | PAGE_NO_RUN;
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
    bool is_usable = entry & PAGE_USER;
    *part = (struct MemoryPart) { address, next, is_usable, is_usable && can_be_written(entry), is_usable && !(entry & PAGE_NO_RUN) };
    while (part->end < last) {
        uint64_t other = look_at(memory, part->end, &next);

        if (other == 0 || ((other ^ entry) & rights) != 0 || can_be_written(other) != can_be_written(entry)) {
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

// Find the entry for a page, or with 21 for a whole table of them. Missing tables are made if
// asked, otherwise the result is NULL.
static uint64_t* find_entry(uint64_t address, int last_shift, bool make_tables) {
    uint64_t low_address = address < USER_START ? address : 0;

    address += low_address != 0 ? LOW_PLACE : 0;
    uint64_t* entry = &processors_page_table()[address >> 39 & (TABLE_SIZE - 1)];

    for (int shift = 30; shift >= last_shift; shift -= 9) {
        if (!(*entry & PAGE_PRESENT)) {
            uint64_t* table = make_tables ? take_table() : NULL;

            if (table == NULL) {
                return NULL;
            }
            // the missing table could stand for pages that are kept free or promised
            for (int i = 0; i < TABLE_SIZE; i++) {
                table[i] = shift == 12 ? *entry : 0;
            }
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

static uint64_t* find_page(uint64_t address, bool make_tables) {
    return find_entry(address, 12, make_tables);
}

// What is in the entry of a page, also if its table is missing
static uint64_t get_entry(uint64_t address) {
    uint64_t next;

    return look_at(user_memory_current(), address, &next);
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

// Do others have this page too, who must not see changes?
static bool has_others(uint64_t entry) {
    return entry & PAGE_SHARED ? entry & PAGE_LOADED : pages_is_shared((const void*) (entry & ADDRESS_MASK));
}

// Before this page changes, make sure that no other program has it. False if there is no memory
// left.
static bool take_page(uint64_t* entry) {
    void* page = (void*) (*entry & ADDRESS_MASK);
    bool is_loaded = *entry & PAGE_LOADED;
    bool is_shared = has_others(*entry);

    if (is_shared) {
        kept_entry = entry;
        void* new = user_memory_take_page();
        kept_entry = NULL;

        if (new == NULL) {
            return false;
        }
        memcpy(reach((uint64_t) new), reach((uint64_t) page), PAGE_SIZE);
        *entry = (uint64_t) new | (*entry & ~(ADDRESS_MASK | PAGE_SHARED | PAGE_LOADED)) | PAGE_USED;
    }
    if (*entry & PAGE_COPY) {
        *entry = (*entry & ~PAGE_COPY) | PAGE_WRITABLE;
    }
    if (is_shared) {
        user_memory_changed(); // another thread could still read the old one
        if (is_loaded) {
            shared_memory_remove_user((uint64_t) page);
        } else {
            pages_release(page);
        }
    } else {
        forget_pages();
    }
    return true;
}

uint8_t* user_memory_add_page(uint64_t address, bool can_write, bool can_run) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL || ((*entry & PAGE_AWAY) && !bring_in(user_memory_current(), entry, get_place(address), PROGRAM_KEEP_FREE_PAGES))) {
        return NULL;
    }

    if (!(*entry & PAGE_PRESENT)) {
        void* page = user_memory_take_page();

        if (page == NULL) {
            return NULL;
        }
        memset(reach((uint64_t) page), 0, PAGE_SIZE);
        *entry = (uint64_t) page | PAGE_PRESENT | PAGE_USER | (has_no_run ? PAGE_NO_RUN : 0);
    } else if (!take_page(entry)) {
        return NULL;
    }

    if (can_write) {
        *entry |= PAGE_WRITABLE;
    }
    if (can_run) {
        *entry &= ~PAGE_NO_RUN;
    }
    *entry |= PAGE_USED; // it is about to be

    return reach(*entry);
}

// Like user_memory_add_page, with the permissions that were promised
static bool add_promised(uint64_t address) {
    uint64_t rights = get_entry(address);

    return user_memory_add_page(address, rights & PAGE_WRITABLE, !(rights & PAGE_NO_RUN)) != NULL;
}

bool user_memory_keep_promise(uint64_t address, uint64_t error_code) {
    uint64_t rights = is_user_address(address) ? get_entry(address) : 0;
    uint64_t first = address / PAGE_SIZE * PAGE_SIZE;
    uint64_t block = address / (PAGES_AT_ONCE * PAGE_SIZE) * (PAGES_AT_ONCE * PAGE_SIZE);

    if (rights & PAGE_AWAY) {
        // after this, it may still have to be copied
        return (rights & PAGE_USER) && !(error_code & 8) && (!(error_code & 2) || can_be_written(rights))
            && (!(error_code & 16) || !(rights & PAGE_NO_RUN)) && bring_in(user_memory_current(), find_page(address, false), get_place(address), PROGRAM_KEEP_FREE_PAGES);
    }
    if ((rights & PAGE_PRESENT) && (rights & PAGE_USER) && (rights & PAGE_COPY) && (error_code & 2)) {
        return take_page(find_page(address, false));
    }

    if ((rights & PAGE_PRESENT) || (rights & PROMISED) != PROMISED || (error_code & 9)
        || ((error_code & 2) && !(rights & PAGE_WRITABLE)) || ((error_code & 16) && (rights & PAGE_NO_RUN)) || !add_promised(first)) {
        return false;
    }
    // the ones next to it are probably next, but nothing else has to leave for those
    for (uint64_t page = block; (swap_available() == 0 || pages_available_for_kernel() > KEEP_WITH_SWAP) && page < block + PAGES_AT_ONCE * PAGE_SIZE; page += PAGE_SIZE) {
        if (is_user_address(page) && get_entry(page) == rights && !add_promised(page)) {
            break;
        }
    }
    return true;
}

uint64_t user_memory_promise(uint64_t start, uint64_t end, bool can_read, bool can_write, bool can_run) {
    uint64_t stop = (start / TABLE_PAGES + 1) * TABLE_PAGES;
    uint64_t promise = can_read || can_write || can_run ? PROMISED | (can_write ? PAGE_WRITABLE : 0) | (has_no_run && !can_run ? PAGE_NO_RUN : 0)
        : PAGE_KEPT_FREE;

    if (stop <= end && start % TABLE_PAGES == 0 && start >= USER_START) {
        uint64_t* table = find_entry(start, 21, true);

        if (table == NULL) {
            return 0;
        }
        if (!(*table & PAGE_PRESENT)) {
            *table = promise;
            return stop;
        }
    }
    stop = stop < end ? stop : end;
    for (uint64_t address = start; address < stop; address += PAGE_SIZE) {
        uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

        bool is_there = entry != NULL && (*entry & (PAGE_PRESENT | PAGE_AWAY));
        if (entry == NULL || (is_there && !user_memory_set_page(address, can_read, can_write, can_run))) {
            return 0;
        }
        if (!is_there) {
            *entry = promise;
        }
    }
    return stop;
}

bool user_memory_set_page(uint64_t address, bool can_read, bool can_write, bool can_run) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL) {
        return false;
    }

    bool is_usable = can_read || can_write || can_run;
    if (*entry & PAGE_FAR) {
        // as below, for a page that others have too
        *entry &= ADDRESS_MASK | PAGE_FAR | PAGE_SHARED | PAGE_LOADED;
        *entry |= (is_usable ? PAGE_USER : 0) | (can_write ? PAGE_COPY : 0) | (has_no_run && !can_run ? PAGE_NO_RUN : 0);
        return true;
    }
    if (*entry & PAGE_SWAPPED) {
        // nobody else gets to see this page, so it can stay where it is
        *entry = (*entry & (ADDRESS_MASK | PAGE_SWAPPED)) | (is_usable ? PAGE_USER : 0) | (can_write ? PAGE_WRITABLE : 0)
            | (has_no_run && !can_run ? PAGE_NO_RUN : 0);
        return true;
    }
    if (!(*entry & PAGE_PRESENT)) {
        if (!is_usable) {
            *entry = PAGE_KEPT_FREE;
            return true;
        }
        if (user_memory_add_page(address, false, false) == NULL) {
            return false;
        }
    }

    if (can_write && (*entry & PAGE_SHARED) && !(*entry & PAGE_LOADED)) {
        if (*entry & PAGE_PROTECTED) {
            return false;
        }
        shared_memory_will_change(*entry & ADDRESS_MASK);
    }

    // the same page as that of another program must not change, even if this one may write now
    bool must_copy = can_write && has_others(*entry);

    // a page that the program can't use keeps what is in it
    *entry &= ADDRESS_MASK | PAGE_SHARED | PAGE_PROTECTED | PAGE_LOADED;
    *entry |= PAGE_PRESENT | (is_usable ? PAGE_USER : 0) | (must_copy ? PAGE_COPY : can_write ? PAGE_WRITABLE : 0);
    *entry |= has_no_run && !can_run ? PAGE_NO_RUN : 0;
    return true;
}

static bool set_shared(uint64_t address, uint64_t page, bool can_read, bool can_write, bool can_run, uint64_t kind) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL || *entry != 0) {
        return false;
    }
    *entry = page | PAGE_PRESENT | PAGE_SHARED | kind;
    shared_memory_add_user(page);
    return user_memory_set_page(address, can_read, can_write, can_run);
}

bool user_memory_set_shared(uint64_t address, uint64_t page, bool can_read, bool can_write, bool can_run, bool is_protected) {
    return set_shared(address, page, can_read, can_write, can_run, is_protected ? PAGE_PROTECTED : 0);
}

bool user_memory_set_loaded(uint64_t address, uint64_t page, bool can_read, bool can_write, bool can_run) {
    return set_shared(address, page, can_read, can_write, can_run, PAGE_LOADED);
}

bool user_memory_set_loaded_away(uint64_t address, struct SharedPage* page, bool can_read, bool can_write, bool can_run) {
    uint64_t* entry = is_user_address(address) ? find_page(address, true) : NULL;

    if (entry == NULL || *entry != 0) {
        return false;
    }
    *entry = to_far(PAGE_SHARED | PAGE_LOADED, page);
    shared_memory_add_far_user(page);
    return user_memory_set_page(address, can_read, can_write, can_run);
}

static uint64_t find_shared_entry(uint64_t address) {
    uint64_t* entry = is_user_address(address) ? find_page(address, false) : NULL;

    return entry != NULL && (*entry & PAGE_PRESENT) && (*entry & PAGE_SHARED) && !(*entry & PAGE_LOADED) ? *entry : 0;
}

uint64_t user_memory_find_shared(uint64_t address) {
    uint64_t entry = find_shared_entry(address);

    return entry != 0 ? (entry & ADDRESS_MASK) + address % PAGE_SIZE : 0;
}

bool user_memory_is_protected(uint64_t address) {
    return find_shared_entry(address) & PAGE_PROTECTED;
}

bool user_memory_is_taken(uint64_t address) {
    return is_user_address(address) && get_entry(address) != 0;
}

uint64_t user_memory_find_free(uint64_t start, uint64_t end, uint64_t size) {
    uint64_t found = start;

    for (uint64_t address = start; address < end && address - found < size;) {
        uint64_t* entry = find_page(address, false);

        if (entry == NULL) {
            bool is_taken = get_entry(address) != 0;

            address = (address / TABLE_PAGES + 1) * TABLE_PAGES;
            found = is_taken ? address : found;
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
        uint64_t next = (address / TABLE_PAGES + 1) * TABLE_PAGES;

        if (entry == NULL && get_entry(address) != 0) {
            if (address % TABLE_PAGES == 0 && next <= end) {
                *find_entry(address, 21, false) = 0;
            } else {
                entry = find_page(address, true); // only a part of it
            }
        }
        if (entry == NULL) {
            address = next;
            continue;
        }
        if (*entry & PAGE_SWAPPED) {
            swap_give_back(place_of(*entry));
            *entry = 0;
        } else if (*entry & PAGE_FAR) {
            shared_memory_remove_far_user(page_of(*entry));
            is_any = true;
            *entry = 0;
        } else if (is_freeing && (*entry & PAGE_LEAVING)) {
            if (*entry & PAGE_SHARED) {
                shared_memory_remove_user(*entry & ADDRESS_MASK);
            } else {
                pages_release((void*) (*entry & ADDRESS_MASK));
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

uint64_t user_memory_empty(uint64_t start, uint64_t end) {
    uint64_t stop = (start / TABLE_PAGES + 1) * TABLE_PAGES;
    uint64_t freed[TABLE_SIZE / 8]; // how many at once, because the stack is small
    bool has_table = find_page(start, false) != NULL;
    size_t count = 0;

    stop = stop < end ? stop : end;
    if (!has_table) {
        return stop;
    }
    for (; start < stop && count < sizeof(freed) / sizeof(freed[0]); start += PAGE_SIZE) {
        uint64_t* entry = find_page(start, false);

        if ((*entry & PAGE_PRESENT) && (*entry & PAGE_USER) && !(*entry & PAGE_SHARED)) {
            freed[count++] = *entry & ADDRESS_MASK;
            *entry = (*entry & (PAGE_USER | PAGE_NO_RUN)) | (can_be_written(*entry) ? PAGE_WRITABLE : 0) | PAGE_KEPT_FREE;
        } else if ((*entry & PAGE_SWAPPED) && (*entry & PAGE_USER)) {
            swap_give_back(place_of(*entry));
            *entry = (*entry & (PAGE_USER | PAGE_NO_RUN)) | (can_be_written(*entry) ? PAGE_WRITABLE : 0) | PAGE_KEPT_FREE;
        }
    }
    if (count > 0) {
        user_memory_changed();
    }
    while (count > 0) {
        pages_release((void*) freed[--count]);
    }
    return start;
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

        if ((entry == NULL || !(*entry & PAGE_PRESENT)) && user_memory_keep_promise(page * PAGE_SIZE, can_write ? 2 : 0)) {
            entry = find_page(page * PAGE_SIZE, false);
        }
        if (can_write && entry != NULL && (*entry & PAGE_PRESENT) && (*entry & PAGE_USER) && (*entry & PAGE_COPY) && !take_page(entry)) {
            return false;
        }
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
    uint64_t* entry = task != NULL && is_user_address(address) ? find_page(address, false) : NULL;

    // The disk can't read it, or there is no memory at all. It is gone, but the kernel must go on.
    if (entry != NULL && (*entry & PAGE_AWAY)) {
        uint64_t old = *entry;
        void* page = pages_alloc_for_program(0);

        if (page == NULL) {
            return false;
        }
        memset(reach((uint64_t) page), 0, PAGE_SIZE);
        *entry = (uint64_t) page | (old & ~(ADDRESS_MASK | PAGE_AWAY | PAGE_SHARED | PAGE_LOADED)) | PAGE_PRESENT;
        if (old & PAGE_FAR) {
            shared_memory_remove_far_user(page_of(old));
        } else {
            swap_give_back(place_of(old));
        }
        return true;
    }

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
