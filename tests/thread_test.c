// Tests for the numbers that threads of Linux programs wait for. Runs on the build
// machine: make test
//
// There are no real threads here. Whenever the thread that is tested rests, a function of
// the test runs, which does what other threads would do.
#include "linux_calls.h"
#include "processors.h"
#include "program.h"
#include "string.h"
#include "tasks.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

// ---- The rest of the kernel ----

static struct Task tasks[MAX_TASKS];
static struct LinuxThread threads[MAX_TASKS];
static struct Task* current;
static uint64_t now;
static bool is_interrupted;
static int num_woken, num_ended, memory_left = 100;
static void (*on_rest)();

struct Task* tasks_current() { return current; }
struct Task* tasks_get(int number) { return &tasks[number]; }
int tasks_number(const struct Task* task) { return task - tasks; }
void tasks_wake(struct Task* task) { (void) task; num_woken++; }
void tasks_free(struct Task* task) { task->state = TASK_FREE; }
bool tasks_is_interrupted() { return is_interrupted; }
uint64_t timer_ms() { return now; }
void timer_rest() { now++; if (on_rest != NULL) on_rest(); CHECK(now < 100000); }
int processors_count() { return 4; }
void* memory_alloc(size_t size) { return memory_left-- > 0 ? calloc(1, size) : NULL; }
void floats_save(uint8_t floats[FLOATS_SIZE]) { (void) floats; }
bool user_memory_check(uint64_t address, uint64_t size, bool can_write) { (void) size; (void) can_write; return address > 4096; }
int64_t linux_read_timeout(int clock, bool is_until, uint64_t address, uint64_t* wait) {
    if (address < 4096) return LINUX_BAD_ADDRESS;
    *wait = *(uint64_t*) address;
    if (is_until) *wait = *wait > now + clock ? *wait - now - clock : 0;
    return 0;
}
void linux_run_copy() {}
static uint64_t shared_start, shared_real; // one page that is shared
uint64_t user_memory_find_shared(uint64_t address) { return shared_start != 0 && address - shared_start < 4096 ? shared_real + address - shared_start : 0; }

static struct Task* new_task(struct Task* program) {
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_FREE) {
            memset(&tasks[i], 0, sizeof(tasks[i]));
            memset(&threads[i], 0, sizeof(threads[i]));
            tasks[i].linux_thread = &threads[i];
            tasks[i].program = program;
            return &tasks[i];
        }
    }
    return NULL;
}
struct Task* program_new_thread() { return new_task(tasks_program(current)); }
void program_start_thread(struct Task* thread, void (*run)()) { (void) run; thread->state = TASK_READY; thread->program->num_threads++; }
#include <setjmp.h>
static jmp_buf ended;
void program_exit_thread(int code) { num_ended += code; longjmp(ended, 1); }

// ---- The tests ----

static uint32_t numbers[4] __attribute__((aligned(8)));
#define ADDRESS(pointer) ((uint64_t) (pointer))
#define WAIT 0
#define WAKE 1
#define MOVE 3
#define WAKE_CHANGE 5
#define MOVE_IF 4
#define WAIT_BITS 9
#define WAKE_BITS 10
#define PRIVATE 128
#define use linux_use_number

static struct Task* make(struct Task* program) {
    struct Task* task = new_task(program);
    task->state = TASK_RESTING;
    return task;
}

// Let a thread wait, as if it had called wait() before.
static void put(struct Task* task, int number, uint32_t bits, uint64_t turn) {
    task->linux_thread->waits_for = ADDRESS(&numbers[number]);
    task->linux_thread->waits_in = tasks_program(task);
    task->linux_thread->wait_bits = bits;
    task->linux_thread->wait_turn = turn;
}

static struct Task* first;
static int64_t result_of_wake;

static void wake_from_other() {
    struct Task* before = current;
    if (now != 50) return;
    current = tasks_get(2);
    numbers[0] = 1;
    result_of_wake = use(ADDRESS(&numbers[0]), WAKE | PRIVATE, 1, 0, 0, 0);
    current = before;
}
static void interrupt_soon() { is_interrupted = now >= 30; }

static void test_wait() {
    uint64_t ms = 20;

    numbers[0] = 0;
    CHECK(use(ADDRESS(&numbers[0]), WAIT, 5, 0, 0, 0) == LINUX_TRY_AGAIN);
    CHECK(use(ADDRESS(&numbers[0]) + 1, WAIT, 0, 0, 0, 0) == LINUX_BAD_VALUE);
    CHECK(use(16, WAIT, 0, 0, 0, 0) == LINUX_BAD_ADDRESS);
    CHECK(use(ADDRESS(&numbers[0]), WAIT, 0, 16, 0, 0) == LINUX_BAD_ADDRESS);
    CHECK(use(ADDRESS(&numbers[0]), WAIT_BITS, 0, 0, 0, 0) == LINUX_BAD_VALUE);
    CHECK(use(ADDRESS(&numbers[0]), 6, 0, 0, 0, 0) == LINUX_UNKNOWN_CALL);

    now = 0;
    CHECK(use(ADDRESS(&numbers[0]), WAIT, 0, ADDRESS(&ms), 0, 0) == LINUX_TIME_IS_UP && now == 20);
    ms = 45; // until then
    CHECK(use(ADDRESS(&numbers[0]), WAIT_BITS, 0, ADDRESS(&ms), 0, 1) == LINUX_TIME_IS_UP && now == 44);
    CHECK(current->linux_thread->waits_for == 0);

    now = 0;
    on_rest = wake_from_other;
    CHECK(use(ADDRESS(&numbers[0]), WAIT | PRIVATE, 0, 0, 0, 0) == 0 && now == 50 && result_of_wake == 1);
    CHECK(use(ADDRESS(&numbers[0]), WAKE, 1, 0, 0, 0) == 0); // nobody left

    now = 0;
    on_rest = interrupt_soon;
    CHECK(use(ADDRESS(&numbers[0]), WAIT, 1, 0, 0, 0) == LINUX_INTERRUPTED && now == 30);
    CHECK(current->linux_thread->waits_for == 0);
    is_interrupted = false;
    on_rest = NULL;
}

static void test_wake() {
    struct Task* waiting[5];
    struct Task* stranger = make(NULL); // another program with the same address

    for (int i = 0; i < 5; i++) {
        waiting[i] = make(first);
        put(waiting[i], 1, UINT32_MAX, 100 - i);
    }
    put(stranger, 1, UINT32_MAX, 0);

    // who waits for the longest time comes first
    num_woken = 0;
    CHECK(use(ADDRESS(&numbers[1]), WAKE, 2, 0, 0, 0) == 2 && num_woken == 2);
    CHECK(waiting[4]->linux_thread->waits_for == 0 && waiting[3]->linux_thread->waits_for == 0 && waiting[0]->linux_thread->waits_for != 0);

    // one thread is gone, and its place isn't used yet
    waiting[2]->state = TASK_FREE;
    CHECK(use(ADDRESS(&numbers[1]), WAKE, INT32_MAX, 0, 0, 0) == 2);
    CHECK(stranger->linux_thread->waits_for != 0);
    stranger->state = TASK_FREE;

    // only some bits
    put(waiting[0], 1, 1, 1);
    put(waiting[1], 1, 2, 2);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_BITS, 5, 0, 0, 2) == 1 && waiting[0]->linux_thread->waits_for != 0);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_BITS, 5, 0, 0, 0) == LINUX_BAD_VALUE);
    CHECK(use(ADDRESS(&numbers[1]), WAKE, 5, 0, 0, 0) == 1);

    // move: wake one, and let two more wait for another number
    numbers[1] = 7;
    for (int i = 0; i < 5; i++) {
        if (i != 2) put(waiting[i], 1, UINT32_MAX, i);
    }
    CHECK(use(ADDRESS(&numbers[1]), MOVE_IF, 1, 2, ADDRESS(&numbers[2]), 8) == LINUX_TRY_AGAIN);
    CHECK(use(ADDRESS(&numbers[1]), MOVE_IF, 1, 2, ADDRESS(&numbers[2]), 7) == 3);
    CHECK(waiting[0]->linux_thread->waits_for == 0 && waiting[1]->linux_thread->waits_for == ADDRESS(&numbers[2]));
    CHECK(waiting[3]->linux_thread->waits_for == ADDRESS(&numbers[2]) && waiting[4]->linux_thread->waits_for == ADDRESS(&numbers[1]));
    CHECK(use(ADDRESS(&numbers[1]), MOVE, 0, INT32_MAX, ADDRESS(&numbers[2]), 0) == 0);
    CHECK(use(ADDRESS(&numbers[1]), MOVE, 0, 1, ADDRESS(&numbers[2]) + 2, 0) == LINUX_BAD_VALUE);
    CHECK(use(ADDRESS(&numbers[2]), WAKE, INT32_MAX, 0, 0, 0) == 3);

    // change the second number, and wake those who wait for it too if it was as it should be
#define CHANGE(what, value, test, with) ((uint32_t) (what) << 28 | (uint32_t) (test) << 24 | ((value) & 0xFFF) << 12 | ((with) & 0xFFF))
    put(waiting[0], 1, UINT32_MAX, 1);
    put(waiting[1], 2, UINT32_MAX, 2);
    numbers[2] = 2;
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE | PRIVATE, 1, 1, ADDRESS(&numbers[2]), CHANGE(0, 0, 4, 2)) == 1 && numbers[2] == 0);
    CHECK(waiting[0]->linux_thread->waits_for == 0 && waiting[1]->linux_thread->waits_for != 0);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]), CHANGE(1, -5, 0, 0)) == 1 && numbers[2] == (uint32_t) -5);
    CHECK(waiting[1]->linux_thread->waits_for == 0);
    put(waiting[1], 2, UINT32_MAX, 2);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]), CHANGE(0, 12, 2, -4)) == 1 && numbers[2] == 12);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]), CHANGE(2, 3, 5, 13)) == 0 && numbers[2] == 15);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]), CHANGE(3 | 8, 1, 1, 15)) == 0 && numbers[2] == 13);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]), CHANGE(4, 1, 3, 12)) == 0 && numbers[2] == 12);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]), CHANGE(5, 1, 3, 12)) == LINUX_UNKNOWN_CALL);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]), CHANGE(1, 1, 6, 12)) == LINUX_UNKNOWN_CALL);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, ADDRESS(&numbers[2]) + 1, 0) == LINUX_BAD_VALUE && numbers[2] == 12);
    CHECK(use(ADDRESS(&numbers[1]), WAKE_CHANGE, 1, 1, 16, 0) == LINUX_BAD_ADDRESS);

    // in shared memory, another program can wait for the same number, at another address
    shared_start = ADDRESS(numbers); shared_real = 0x7000;
    stranger->state = TASK_RESTING;
    stranger->linux_thread->waits_for = 0x7004; stranger->linux_thread->waits_in = NULL; stranger->linux_thread->wait_bits = UINT32_MAX;
    put(waiting[0], 1, UINT32_MAX, 5);
    CHECK(use(ADDRESS(&numbers[1]), WAKE | PRIVATE, 5, 0, 0, 0) == 1 && waiting[0]->linux_thread->waits_for == 0);
    CHECK(use(ADDRESS(&numbers[2]), WAKE, 5, 0, 0, 0) == 0);
    CHECK(use(ADDRESS(&numbers[1]), MOVE, 0, 5, ADDRESS(&numbers[2]), 0) == 0 && stranger->linux_thread->waits_for == 0x7008);
    CHECK(use(ADDRESS(&numbers[2]), WAKE, 5, 0, 0, 0) == 1 && stranger->linux_thread->waits_for == 0);
    shared_start = 0;
    stranger->state = TASK_FREE;
}

static void test_start() {
    const uint64_t flags = 0x3D0F00; // as the C library does it
    struct CpuState state = { .rax = 56, .rbx = 1234, .rsp = 1 };
    int32_t parent_number = 0, own_number = 99;

    current = first;
    current->linux_thread->state = &state;
    current->signals_blocked = 6;
    int64_t number = linux_start_thread(flags, 0x5000, ADDRESS(&parent_number), ADDRESS(&own_number), 0x7000);
    CHECK(number > 0 && parent_number == number && own_number == 99 && first->num_threads == 1);
    struct Task* thread = &tasks[number];
    const struct CpuState* start = &thread->linux_thread->start_state;
    CHECK(thread->program == first && thread->thread_pointer == 0x7000 && thread->signals_blocked == 6);
    CHECK(start->rax == 0 && start->rbx == 1234 && start->rsp == 0x5000);

    CHECK(linux_start_thread(flags & ~0x400ull, 0x5000, 0, 0, 0) == LINUX_BAD_VALUE); // its own files
    CHECK(linux_start_thread(flags, 0, 0, 0, 0) == LINUX_BAD_VALUE);
    CHECK(linux_start_thread(flags, 0x5000, 0, 0, UINT64_MAX) == LINUX_NOT_PERMITTED);
    memory_left = 0;
    CHECK(linux_start_thread(flags, 0x5000, 0, 0, 0) == LINUX_NO_MEMORY && first->num_threads == 1);
    memory_left = 100;

    // whoever waits for its end hears of it
    numbers[3] = number;
    thread->linux_thread->number_address = ADDRESS(&numbers[3]);
    put(first, 3, UINT32_MAX, 0);
    current = thread;
    if (setjmp(ended) == 0) linux_exit_thread(3);
    CHECK(num_ended == 3 && numbers[3] == 0 && first->linux_thread->waits_for == 0);

    uint64_t processors = 0;
    CHECK(linux_get_processors(0, 8, ADDRESS(&processors)) == 8 && processors == 15);
    CHECK(linux_get_processors(0, 4, ADDRESS(&processors)) == LINUX_BAD_VALUE);
    CHECK(linux_get_processors(77, 8, ADDRESS(&processors)) == LINUX_NO_PROGRAM);
}

int main() {
    first = make(NULL);
    make(first);
    current = first;
    test_wait();
    test_wake();
    test_start();
    printf("All thread tests passed\n");
}
