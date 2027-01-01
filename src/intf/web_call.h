#pragma once

#include <stdint.h>

// Lets programs get something from the web. Programs have this struct too (see
// programs/lib/app.h), so it must never change.
struct WebAnswer {
    uint32_t room; // how much fits, filled in by the program
    uint32_t size; // how much arrived
    uint32_t is_cut; // there was more than that
    char address[1400]; // where it came from in the end
    char type[100]; // like "text/html; charset=utf-8", or empty
    char problem[100]; // what went wrong, or empty
};

// Returns 0, PROBLEM_WEB with the reason in the answer, or another problem. Esc
// and Ctrl+C stop it.
int64_t web_call_get(uint64_t url_address, uint64_t data_address, uint64_t answer_address);
