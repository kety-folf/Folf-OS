#pragma once

#include <stdbool.h>
#include <stdint.h>

// The screen, as Linux programs use it: they write commands between the text, which
// start with Escape. It knows the commands of the "linux" terminal, and some more that
// programs use without asking.

struct LinuxCursor {
    int column;
    int row;
    int text_color; // 0 to 15, or -1 for the normal one
    int back_color;
    bool is_bold;
    bool is_reversed;
    bool has_lines; // letters are parts of lines and boxes
};

// What programs that were started by each other share
struct LinuxScreen {
    char command[64]; // the start of a command, without Escape
    uint32_t length; // with Escape, so 0 if there is none
    uint32_t letter; // of more than one byte, while it isn't complete
    int letter_bytes; // that are missing

    struct LinuxCursor now; // its column and row are in the console
    struct LinuxCursor saved;
    bool lines_sets[2]; // which of the two sets of letters are lines
    int set;

    bool is_at_end; // the next letter goes to the next row
    bool is_cut; // letters after the end of a row stay there
    bool is_inserting;
    bool has_other_arrows; // the arrows send something else
    int top; // only the rows from here to the bottom move
    int bottom;
    int known_rows; // if the window has another size now, all rows move

    // The screen from before, while a program uses another one, or NULL
    uint16_t* old_cells;
    bool is_placed; // the program chose places for its text since it started to read single keys
    int old_rows;
    struct LinuxCursor old_cursor;
};

struct LinuxInput;

void linux_screen_init(struct LinuxScreen* screen);

// Write one byte on the console of the current task. Answers to questions are added to
// what was typed.
void linux_screen_write(struct LinuxInput* input, uint8_t byte);

// Use the color of this screen for what the current task prints itself.
void linux_screen_use_color(const struct LinuxScreen* screen);

// The last program ended, so get the old screen back.
void linux_screen_end(struct LinuxScreen* screen);
