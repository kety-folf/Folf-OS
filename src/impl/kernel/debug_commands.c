#include "debug_commands.h"
#include "crash.h"
#include "layout.h"
#include "memory.h"
#include "pages.h"
#include "print.h"
#include "string.h"
#include "swap.h"

static void print_kilobytes(const char* name, uint64_t bytes) {
    print_str(name);
    print_number(bytes / 1024);
    print_str(" KB\n");
}

void command_memory(char* unused1, char* unused2) {
    (void) unused1;
    (void) unused2;

    print_kilobytes("Free:            ", pages_available() * PAGE_SIZE);
    print_kilobytes("Used:            ", (pages_total() - pages_available()) * PAGE_SIZE);
    if (swap_is_on()) {
        print_kilobytes("In the swap file: ", swap_used() * PAGE_SIZE);
    }
    print_kilobytes("Kernel itself:   ", kernel_end - kernel_start);
    print_kilobytes("In memory_alloc: ", memory_used());
    print_str("Pieces in use:   ");
    print_number(memory_count());
    print_newline();
}

static uint64_t use_all_stack(uint64_t depth) {
    volatile uint64_t space[16];

    if (depth == UINT64_MAX) {
        return 0; // it runs out long before this
    }
    space[depth % 16] = depth;
    return use_all_stack(depth + 1) + space[0];
}

// Each of these is a mistake on purpose. The compiler isn't told what the
// values are, or it would warn or remove them.
void command_crash(char* how, char* unused) {
    (void) unused;
    volatile uint64_t zero = 0;

    if (how == NULL) {
        print_str("Restarts the computer. Choose one of:\n");
        print_str("  crash null    use a NULL pointer\n");
        print_str("  crash divide  divide by zero\n");
        print_str("  crash code    change the kernel's code\n");
        print_str("  crash stack   call a function forever\n");
        print_str("  crash free    free memory twice\n");
        print_str("  crash end     write past the end of memory\n");
    } else if (same_name(how, "null")) {
        *(volatile uint8_t*) zero = 1;
    } else if (same_name(how, "divide")) {
        print_number(100 / zero); // GCC avoids dividing for 1 / zero
    } else if (same_name(how, "code")) {
        *(volatile uint8_t*) kernel_start = 1;
    } else if (same_name(how, "stack")) {
        print_number(use_all_stack(0));
    } else if (same_name(how, "free")) {
        uint8_t* first = memory_alloc(100);
        uint8_t* second = memory_alloc(100);
        memory_free(first);
        memory_free(first);
        memory_free(second);
    } else if (same_name(how, "end")) {
        volatile uint8_t* memory = memory_alloc(100);
        memory[100 + zero] = 1;
        memory_free((void*) memory);
    } else {
        print_str("Type crash on its own for a list.\n");
    }
}
