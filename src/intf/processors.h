#pragma once

#include <stdbool.h>
#include <stdint.h>

// A processor is anything that can run a program: a core, or one of the two
// threads of a core that has them.
#define MAX_PROCESSORS 16

// Start the other processors. They wait for programs to run. Call when
// everything else is ready.
void processors_start();

// How many there are, and which one this is. The first is 0.
int processors_count();
int processors_current();

// The table that a processor finds memory with (see user_memory.c).
uint64_t* processors_page_table();
uint64_t* processors_page_table_of(int number);

// Make other processors forget the pages that they remember, and wait until they have.
// There is a bit for each one. Only with the lock.
void processors_forget_pages(uint32_t numbers);

// A processor with nothing to do looks again.
void processors_wake(int number);

// Stop all the others for good, to show the crash screen.
void processors_stop_others();

// Only one processor may run kernel code at a time. Take this lock when a
// program enters the kernel, and release it before going back. It belongs to
// the processor, not the task, so it stays locked while switching tasks.
void kernel_lock();
bool kernel_try_lock(); // false if another processor has it
void kernel_unlock();
