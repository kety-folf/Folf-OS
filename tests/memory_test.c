// Tests for the memory manager. Runs on the build machine: make test
#include "crash.h"
#include "memory.h"
#include "pages.h"
#include "string.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// Run something that should crash, and check the message.
static jmp_buf after_crash;
static const char* crash_reason;
void crash(const char* reason) {
    crash_reason = reason;
    longjmp(after_crash, 1);
}
#define CHECK_CRASH(code, text) do { \
    crash_reason = NULL; \
    if (setjmp(after_crash) == 0) { code; } \
    CHECK(crash_reason != NULL && strstr(crash_reason, text) != NULL); \
} while (0)
char* strstr(const char* text, const char* find);

#define MB (1024 * 1024ull)
#define START (1024 * MB)
#define SIZE (16 * MB)

static void test_pages() {
    pages_init();
    CHECK(pages_alloc(1) == NULL);
    pages_add(0, 0x9FC00); // the first 1 MB is never used
    CHECK(pages_total() == 0);
    pages_add(5 * MB + 1, 5 * MB + 5 * 4096 - 1); // only whole pages
    CHECK(pages_total() == 3 && pages_available() == 3);
    pages_add(5 * MB, 5 * MB + 5 * 4096); // overlapping parts count once
    CHECK(pages_total() == 5);
    pages_add(3000 * MB, 9000 * MB); // stops at 3 GB
    CHECK(pages_total() == 5 + 72 * 256);

    // more than that needs longer lists, which keep what was there
    pages_init();
    pages_add(START, START + SIZE);
    uint8_t* first = pages_alloc(3);
    CHECK(pages_grow(2000 * MB) && pages_available() == 4096 - 3); // short enough already
    CHECK(pages_grow(70000 * MB) && pages_available() == 4096 - 3 - 2 * 547);
    pages_add(3000 * MB, 9000 * MB);
    pages_add(69999 * MB, 80000 * MB);
    CHECK(pages_total() == 4096 + 6001 * 256);
    void* high = pages_alloc(5000 * 256);
    CHECK(high == (void*) (3000 * MB));
    CHECK(pages_alloc(1001 * 256) == NULL);
    pages_free(high, 5000 * 256);
    pages_free(first, 3);
    CHECK_CRASH(pages_free(first, 1), "not in use");
    CHECK_CRASH(pages_free((void*) (70001 * MB), 1), "bad address");

    pages_init();
    CHECK(!pages_grow(70000 * MB)); // no memory for that
    pages_add(8 * MB, 9 * MB);
    pages_take(8 * MB + 4096 * 10 + 5, 8 * MB + 4096 * 11 + 5); // touches 2 pages
    CHECK(pages_available() == 254);
    CHECK(pages_alloc(245) == NULL && pages_alloc(0) == NULL && pages_alloc(UINT64_MAX) == NULL);
    uint8_t* big = pages_alloc(244);
    CHECK(big == (uint8_t*) (8 * MB + 4096 * 12));
    CHECK(pages_alloc(10) == (void*) (8 * MB) && pages_available() == 0 && pages_alloc(1) == NULL);
    pages_free(big + 4096 * 3, 2);
    CHECK(pages_alloc(3) == NULL && pages_alloc(2) == big + 4096 * 3);
    CHECK_CRASH(pages_free(big + 1, 1), "bad address");
    CHECK_CRASH(pages_free((void*) (8 * MB + 4096 * 10), 1), "not in use"); // was taken
    pages_free(big, 1);
    CHECK_CRASH(pages_free(big, 1), "not in use");
    CHECK_CRASH(pages_free((void*) (3072 * MB), 1), "bad address");
}

// A part that only programs get
// Pages that several programs have
static void test_shared_pages() {
    pages_init();
    pages_add(START, START + SIZE);
    void* page = pages_alloc(1);
    uint64_t free = pages_available();
    CHECK(!pages_is_shared(page) && pages_share(page) && pages_is_shared(page));
    uint64_t list = free - pages_available();
    CHECK(list > 0 && list < 80);
    for (int i = 1; i < 255; i++) CHECK(pages_share(page));
    CHECK(!pages_share(page)); // then it must be copied
    for (int i = 0; i < 255; i++) { CHECK(pages_is_shared(page)); pages_release(page); CHECK(pages_available() == free - list); }
    CHECK(!pages_is_shared(page));
    pages_release(page);
    CHECK(pages_available() == free - list + 1);
    pages_init();
    pages_add(START, START + SIZE);
    page = pages_alloc(4096);
    CHECK(page != NULL && !pages_share(page)); // no room for the list
}

static void test_kept_pages() {
    pages_init();
    pages_add(START, START + SIZE);
    pages_keep_for_programs(START + 4 * MB, START + 8 * MB);
    CHECK(pages_available() == 4096 && pages_available_for_kernel() == 3072);
    CHECK(pages_alloc(8 * 256 + 1) == NULL); // not in a row
    CHECK(pages_alloc(8 * 256) == (void*) (START + 8 * MB));
    CHECK(pages_alloc(4 * 256) == (void*) START && pages_alloc(1) == NULL && pages_alloc_low(1) == NULL);
    CHECK(pages_available() == 1024 && pages_available_for_kernel() == 0);
    for (int i = 0; i < 1024; i++) CHECK(pages_alloc_for_program(0) == (void*) (START + 4 * MB + i * 4096));
    CHECK(pages_alloc_for_program(0) == NULL && pages_available() == 0);
    pages_free((void*) (START + 4 * MB + 5 * 4096), 1);
    pages_free((void*) (START + 4 * MB + 3 * 4096), 1);
    CHECK(pages_alloc(1) == NULL && pages_available_for_kernel() == 0);
    CHECK(pages_alloc_for_program(9) == (void*) (START + 4 * MB + 3 * 4096) && pages_alloc_for_program(9) == (void*) (START + 4 * MB + 5 * 4096));
    pages_free((void*) START, 10);
    CHECK(pages_alloc_for_program(9) == (void*) (START + 9 * 4096) && pages_alloc_for_program(9) == NULL); // 9 are left
    CHECK(pages_alloc(9) == (void*) START); // in a row
    pages_free((void*) START, 9);
    pages_free((void*) (START + 4 * MB), 1024);
    CHECK(pages_available_for_kernel() == 9 && pages_available() == 1033);

    // programs get the last ones, and the newest free one is used first if it is after them
    pages_init();
    pages_add(START, START + 4 * MB);
    for (int i = 1; i <= 1000; i++) CHECK(pages_alloc_for_program(24) == (void*) (START + 4 * MB - i * 4096));
    CHECK(pages_alloc_for_program(24) == NULL);
    for (int i = 0; i < 8; i++) pages_free((void*) (START + 4 * MB - (i * 100 + 1) * 4096), 1);
    for (int i = 0; i < 8; i++) CHECK(pages_alloc_for_program(24) == (void*) (START + 4 * MB - (i * 100 + 1) * 4096));
    CHECK(pages_alloc(24) == (void*) START && pages_alloc_single() == NULL);
    pages_init();
}

static void start() {
    pages_init();
    pages_add(START, START + SIZE);
}

static void test_basics() {
    start();
    uint64_t all = pages_available();
    CHECK(memory_alloc(0) == NULL && memory_alloc(SIZE + 1) == NULL && memory_alloc(SIZE) == NULL);
    CHECK(memory_alloc(SIZE_MAX) == NULL && memory_alloc(SIZE_MAX - 8) == NULL);
    memory_free(NULL);

    uint8_t* a = memory_alloc(1);
    uint8_t* b = memory_alloc(100);
    memory_free(b);
    CHECK(memory_alloc(90) == b); // the space is used again
    memory_free(b);
    b = memory_alloc(100);
    uint8_t* c = memory_alloc(3 * MB);
    CHECK(a != NULL && b != NULL && c != NULL && memory_used() == 101 + 3 * MB && memory_count() == 3);
    memset(c, 0xFF, 3 * MB);
    memset(b, 0xFF, 100);
    memory_free(b);
    uint8_t* d = memory_alloc(90);
    for (int i = 0; i < 90; i++) CHECK(d[i] == 0);
    memory_free(a); memory_free(c); memory_free(d);
    CHECK(pages_available() == all && memory_used() == 0 && memory_count() == 0);
}

static void test_mistakes() {
    start();
    uint8_t* a = memory_alloc(100);
    uint8_t* b = memory_alloc(100);
    uint8_t* c = memory_alloc(100);
    memory_free(a);
    CHECK_CRASH(memory_free(a), "not in use");
    CHECK_CRASH(memory_free(b + 1), "not in use");
    CHECK_CRASH(memory_free(b + 16), "");
    memory_free(b); // joined with a
    CHECK_CRASH(memory_free(b), "not in use");
    c[100] ^= 1;
    CHECK_CRASH(memory_free(c), "past the end");
    c[100] ^= 1;
    memory_free(c);
}

// Thousands of random sizes: nothing may overlap, and all of it must come back.
static void test_random() {
    static struct { uint8_t* memory; uint32_t size; uint8_t value; } pieces[500];
    start();
    uint64_t all = pages_available();
    int failed = 0;
    srand(1);
    for (int round = 0; round < 200000; round++) {
        int i = rand() % 500;
        if (pieces[i].memory != NULL) {
            uint32_t size = pieces[i].size;
            CHECK(pieces[i].memory[0] == pieces[i].value && pieces[i].memory[size - 1] == pieces[i].value);
            CHECK(pieces[i].memory[rand() % size] == pieces[i].value);
            memory_free(pieces[i].memory);
            pieces[i].memory = NULL;
        } else {
            uint32_t size = 1 + rand() % (rand() % 100 == 0 ? 600000 : rand() % 10 == 0 ? 9000 : 200);
            uint8_t* memory = memory_alloc(size);
            if (memory == NULL) { failed++; continue; }
            CHECK((uint64_t) memory % 16 == 0 && memory[0] == 0 && memory[size - 1] == 0);
            memset(memory, round, size);
            pieces[i].memory = memory; pieces[i].size = size; pieces[i].value = round;
        }
    }
    for (int i = 0; i < 500; i++) memory_free(pieces[i].memory);
    CHECK(pages_available() == all && memory_used() == 0 && memory_count() == 0);
    CHECK(failed < 20000);
}

static void test_running_out() {
    start();
    uint64_t all = pages_available();
    static uint8_t* pieces[20000];
    int count = 0;
    while ((pieces[count] = memory_alloc(1000)) != NULL) count++;
    CHECK(count > 15000 && pages_available() < 16);
    for (int i = 0; i < count; i += 2) memory_free(pieces[i]);
    CHECK(memory_alloc(3000) == NULL); // only small gaps
    for (int i = 1; i < count; i += 2) memory_free(pieces[i]);
    CHECK(pages_available() == all);
    uint8_t* big = memory_alloc(SIZE - 4096);
    CHECK(big != NULL);
    memory_free(big);
}

int main() {
    // pretend RAM at an address the page list covers
    CHECK(mmap((void*) START, SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*) START);
    test_pages();
    test_shared_pages();
    test_kept_pages();
    test_basics();
    test_mistakes();
    test_random();
    test_running_out();
    printf("memory: all tests passed\n");
    return 0;
}
