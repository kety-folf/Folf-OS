#pragma once

#include <stddef.h>

// Read a line from the keyboard, showing it as it is typed. Size includes the
// zero at the end; extra keys are ignored.
void input_read_line(char* line, size_t size);
