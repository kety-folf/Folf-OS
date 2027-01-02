#pragma once

#include "linux_program.h"

#include <stdbool.h>
#include <stdint.h>

// A terminal that a program makes, instead of a window. Programs such as tmux do that, to
// show what others print in their own way. It has two ends: who made it is the keeper, and
// gets what is printed and gives what is typed. Everyone else has the normal end, where it
// looks like any other terminal: typing is shown, can be corrected, and Ctrl+C works.
struct Terminal;

enum TerminalEnd {
    TERMINAL_KEEPER,
    TERMINAL_NORMAL,
};

// The one who makes it has the first end. NULL if there is no memory or are too many.
struct Terminal* terminal_make();
struct Terminal* terminal_find(int number);
bool terminal_open(struct Terminal* terminal, enum TerminalEnd end); // false if it isn't allowed now
void terminal_close(struct Terminal* terminal, enum TerminalEnd end);

// Programs belong to a terminal too, even if they have no open file for it. A session is
// the programs that one of them started there, and is named after its number.
void terminal_join(struct Terminal* terminal);
void terminal_leave(struct Terminal* terminal);
void terminal_end_session(struct Terminal* terminal); // the first one has ended

int terminal_number(const struct Terminal* terminal);
int terminal_session(const struct Terminal* terminal); // 0 if it has none
int terminal_group(const struct Terminal* terminal); // the one that gets what is typed
void terminal_set_session(struct Terminal* terminal, int session, int group);
void terminal_set_group(struct Terminal* terminal, int group);
void terminal_set_locked(struct Terminal* terminal, bool is_locked);
struct LinuxTerminal* terminal_settings(struct Terminal* terminal);
void terminal_settings_changed(struct Terminal* terminal);
void terminal_forget(struct Terminal* terminal, enum TerminalEnd end, bool typed, bool printed);

// rows, columns and two that are for pixels
const uint16_t* terminal_size(const struct Terminal* terminal);
void terminal_set_size(struct Terminal* terminal, const uint16_t size[4]);

// The same as in streams.h
int64_t terminal_read(struct Terminal* terminal, enum TerminalEnd end, uint8_t* data, uint64_t size, bool can_wait);
int64_t terminal_write(struct Terminal* terminal, enum TerminalEnd end, const uint8_t* data, uint64_t size, bool can_wait);
bool terminal_can_write(const struct Terminal* terminal, enum TerminalEnd end);
bool terminal_is_cut(const struct Terminal* terminal, enum TerminalEnd end);
uint32_t terminal_waiting(const struct Terminal* terminal, enum TerminalEnd end);
bool terminal_can_read(const struct Terminal* terminal, enum TerminalEnd end);
uint64_t terminal_news(const struct Terminal* terminal);
