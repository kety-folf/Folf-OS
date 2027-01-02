#include "swap_call.h"
#include "open_files.h"
#include "pages.h"
#include "permissions.h"
#include "print.h"
#include "string.h"
#include "swap.h"
#include "user_memory.h"

#define MEGABYTE (1024 * 1024)

// Of the file, in whole megabytes. A page or two of it can't be used.
static uint64_t get_size() {
    return (swap_total() * PAGE_SIZE + MEGABYTE - 1) / MEGABYTE * MEGABYTE;
}

int64_t swap_call_get(uint64_t address, uint64_t size, uint64_t is_all) {
    struct SwapDetails details = {
        .may_change = !permissions_is_portable() && permissions_is_admin(),
        .is_installed = !permissions_is_portable(),
        .size = get_size(),
        .used = swap_used() * PAGE_SIZE,
    };

    if (is_all) {
        details.most_size = swap_most_size();
        details.good_size = swap_good_size();
    }
    size = size < sizeof(details) ? size : sizeof(details);
    if (!user_memory_check(address, size, true)) {
        return PROBLEM_BAD_ADDRESS;
    }
    memcpy((void*) address, &details, size);
    return 0;
}

int64_t swap_call_change(uint64_t size) {
    if (!permissions_is_portable() && !permissions_is_admin()) {
        return SWAP_ONLY_ADMINS;
    }
    return swap_change(size, NULL);
}

// ---- The command ----

static uint32_t shown; // percent

static void show_progress(uint32_t percent) {
    if (percent / 10 != shown / 10) {
        print_number(percent);
        print_str("% ");
        shown = percent;
    }
}

static void print_wrong(const char* problem) {
    print_set_color(PRINT_COLOR_LIGHT_RED, PRINT_COLOR_BLACK);
    print_start_line();
    print_str("swap: ");
    print_str(problem);
    print_newline();
    print_set_color(PRINT_COLOR_WHITE, PRINT_COLOR_BLACK);
}

static void print_now() {
    if (!swap_is_on()) {
        print_str("There is no swap file. An admin can make one: swap on, or swap on 2G\n");
        return;
    }
    print_str("Swap file: ");
    print_number(get_size() / MEGABYTE);
    print_str(" MB, ");
    print_number(swap_used() * PAGE_SIZE / MEGABYTE);
    print_str(" MB used\n");
}

void command_swap(char* what, char* size) {
    bool is_on = what != NULL && strcmp(what, "on") == 0;
    bool is_off = what != NULL && strcmp(what, "off") == 0 && size == NULL;

    if (what == NULL) {
        print_now();
        return;
    }
    if (!is_on && !is_off) {
        print_str("Usage: swap | swap on [size, like 2G] | swap off\n");
        return;
    }
    if (!permissions_is_portable() && !permissions_is_admin()) {
        print_wrong(swap_problem(SWAP_ONLY_ADMINS));
        return;
    }

    uint64_t bytes = is_off ? 0 : size != NULL ? swap_read_size(size) : swap_good_size();
    enum SwapProblem problem = SWAP_BAD_SIZE;
    if (is_on && size == NULL && bytes < SWAP_LEAST_SIZE) {
        problem = permissions_is_portable() ? SWAP_IS_PORTABLE : SWAP_NO_SPACE;
    } else if (is_off || bytes != 0) {
        shown = 0;
        problem = swap_change(bytes, show_progress);
        print_start_line();
    }
    if (problem != SWAP_FINE) {
        print_wrong(swap_problem(problem));
    }
    print_now();
}
