#pragma once

#include "vga.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// A screen of text with its own keyboard input. There is one from the start, for
// the command line, and each window of the desktop has another. Every task
// belongs to one, and only prints there. One more is never shown, for programs that go on
// without a window.

#define MAX_CONSOLES 9
#define CONSOLE_KEYS 128

// The biggest one. On a bigger screen, the rest stays black.
#define CONSOLE_MAX_COLUMNS 240
#define CONSOLE_MAX_ROWS 80

struct Task;

// A command that is being typed (see input.c)
struct Input {
    void (*prompt)(); // NULL if there is none
    const char* typed;
    size_t length;
    int start_column; // where it starts, after the prompt
    bool is_covered; // by something from the background
    uint64_t covered_time;
};

// A part of the text, in cells
struct ConsoleBox {
    int column;
    int row;
    int columns;
    int rows;
};

struct Console {
    bool is_used;
    uint32_t id; // never used again, unlike its place
    struct Task* owner; // its command line
    struct Task* volatile foreground; // who gets the keys
    volatile bool is_closing; // the command line must end as soon as it can

    // The text. The first console is on the video card in text mode, and the
    // others are always in memory.
    uint16_t* cells;
    uint16_t memory[CONSOLE_MAX_COLUMNS * CONSOLE_MAX_ROWS];
    int stride; // cells from one row to the next
    int columns; // how much is visible
    int rows;
    int column;
    int row;

    // Typed, but not read yet. The interrupt handler only changes the ends, and
    // whoever reads only changes the starts.
    volatile char typed[CONSOLE_KEYS];
    volatile size_t typed_start;
    volatile size_t typed_end;
    volatile uint8_t pressed[CONSOLE_KEYS]; // the same keys for games
    volatile size_t pressed_start;
    volatile size_t pressed_end;
    volatile bool is_stop_pressed;
    struct Input input;

    // The last click of the mouse: column | row << 16, and CLICK_... from app_screen.h
    uint64_t click;
    uint64_t click_time;
    bool is_click_waiting;
    bool is_release_waiting;
    int turned; // steps of the wheel that the program hasn't read yet, down is positive
    bool is_close_waiting; // it should ask about changes that aren't saved

    // A picture on top of the text, or NULL. It covers whole cells, and belongs to
    // one task.
    uint32_t* pixels;
    struct ConsoleBox pixels_box;
    struct Task* pixels_owner;
    uint32_t pixels_version; // never 0

    // The second screen, for games. Not used on the video card.
    bool is_game_shown;
    bool had_game;
    uint16_t game_cells[VGA_WIDTH * VGA_HEIGHT];
    uint8_t game_font[256][VGA_CHARACTER_SIZE];
    uint32_t font_version; // changes with the font
};

void console_init(); // before printing anything, but after boot_info_init

struct Console* console_main();
struct Console* console_background();
struct Console* console_current(); // of the current task
int console_number(const struct Console* console); // the main one is 0
struct Console* console_open(); // an empty one, or NULL if all are used
void console_release(struct Console* console);

// Change how much is visible. Not for the first one. Rows at the top are lost if
// the cursor would not fit any more. What is too wide comes back later.
void console_resize(struct Console* console, int columns, int rows);

// Which one gets the keys: NULL for none.
struct Console* console_focused();
void console_focus(struct Console* console);

// Move the first one between the video card and memory. In graphics mode there is
// no text on the video card.
void console_move_main(bool to_memory);

// From now on, everything is printed on the first one.
void console_start_crash();
bool console_is_crashing();

// What is on a console now
struct ConsolePicture {
    const uint16_t* cells;
    int stride;
    int columns;
    int rows;
    bool is_game;
    const uint8_t (*font)[VGA_CHARACTER_SIZE];
    uint32_t font_version;
    int cursor; // the number of the cell, or -1 for none
    const uint32_t* pixels; // on top of the text, or NULL
    struct ConsoleBox pixels_box;
    uint32_t pixels_version; // 0 if there are none
};
void console_get_picture(const struct Console* console, struct ConsolePicture* picture);

// Put pixels on top of the text of the current console. The box must fit, and has
// FONT_WIDTH x FONT_HEIGHT pixels for each cell. False if there is no memory.
bool console_show_pixels(const struct ConsoleBox* box, const uint32_t* pixels);
void console_remove_pixels(struct Console* console);

// ---- For games, on the current console. The same as in vga.h. ----

void console_start_game();
void console_end_game();
void console_show_game(const uint16_t cells[VGA_WIDTH * VGA_HEIGHT]);
void console_set_character(uint8_t character, const uint8_t rows[VGA_CHARACTER_SIZE]);
