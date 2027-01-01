#pragma once

#include <stdint.h>

// Give the CPU a spare stack for when the normal one is full.
void gdt_init();
void gdt_init_processor(int number, uint64_t spare_stack_top); // for the others

// Each processor uses its own part of the table, so that shows which one this
// is. Programs can't change it.
int gdt_get_processor();

// The address of this processor's task state. linux_call_entry finds the kernel's
// stack there.
uint64_t gdt_get_task_state();

// Set where this processor starts its stack when a program is interrupted.
void gdt_set_kernel_stack(uint64_t stack_top);
