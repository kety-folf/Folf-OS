#pragma once

#include "folf.h"

// Turns a web page (HTML) into lines of text that fit on the screen.

struct Cell {
    uint8_t character;
    uint8_t color;
    uint16_t link; // its number + 1, or 0
};

struct Line {
    uint32_t start; // of its cells
    uint16_t length;
    uint8_t indent;
    bool is_heading;
};

struct Link {
    uint32_t start; // the address, as it stands in the page
    uint32_t length;
    uint32_t first_line;
    uint32_t last_line;
};

// The caller gives it room, and everything stops when that is full.
struct Page {
    const char* text; // the HTML
    uint32_t size;
    struct Cell* cells;
    uint32_t max_cells;
    uint32_t num_cells;
    struct Line* lines;
    uint32_t max_lines;
    uint32_t num_lines;
    struct Link* links;
    uint32_t max_links; // at most 65535
    uint32_t num_links;
    bool is_full;

    char title[120];
    uint32_t base_start; // from <base href>, or length 0
    uint32_t base_length;
    int64_t place_line; // where the wanted place is, or -1
};

#define MIN_PAGE_WIDTH 20

// Place is the part of the address after #, or NULL. Plain text is shown as it is.
void page_lay_out(struct Page* page, int width, const char* place, bool is_plain);
