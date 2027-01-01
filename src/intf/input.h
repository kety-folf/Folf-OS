#pragma once

#include <stdbool.h>
#include <stddef.h>

// Read a line from the keyboard, showing it as it is typed. Size includes the
// zero at the end; extra keys are ignored.
void input_read_line(char* line, size_t size);

// For programs: read a line, with the Enter at its end unless it is too long for
// size. Returns how long it is: 0 for Ctrl+D, or if the program must stop waiting.
size_t input_read_text(char* text, size_t size, bool is_shown);

// The same as input_read_line, but show * for each key.
void input_read_password(char* line, size_t size);

// The same as input_read_line, after a prompt. If a program in the background
// prints something, the prompt and line move below it.
void input_read_command(char* line, size_t size, void (*print_prompt)());

// Call before printing from the background.
void input_make_room();

// Call again and again while waiting for a key.
void input_idle();
