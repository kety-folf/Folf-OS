#pragma once

#include <stdint.h>

// Places in memory, from linker.ld and main.asm. Only their addresses matter.
extern uint8_t kernel_start[];
extern uint8_t text_end[];
extern uint8_t read_only_end[];
extern uint8_t kernel_end[];

extern uint8_t stack_guard[]; // one page that must never be used
extern uint8_t stack_bottom[];
extern uint8_t stack_top[];

extern uint64_t page_table_l2[]; // for the first 4 GB
extern uint64_t page_table_l3[];
extern uint64_t page_table_l4[];
