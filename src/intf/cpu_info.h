#pragma once

#include <stdint.h>

// What the processor says about itself.

#define CPU_NAME_SIZE 49
void cpu_get_name(char name[CPU_NAME_SIZE]); // like "AMD Ryzen 5 5600X 6-Core Processor", or empty

// Who made the virtual machine, like "VMwareVMware". Empty on a real computer.
#define CPU_MACHINE_SIZE 13
void cpu_get_machine(char name[CPU_MACHINE_SIZE]);

// A clock that counts very fast, and at the same speed all the time on newer processors.
// Good for measuring short times.
uint64_t cpu_cycles();
